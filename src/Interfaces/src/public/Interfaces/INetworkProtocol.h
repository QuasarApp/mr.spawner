//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_INETWORKPROTOCOL_H
#define INTERFACES_INETWORKPROTOCOL_H

#include "Interfaces/global.h"

#include "Interfaces/ToolRequest.h"
#include "Interfaces/ToolResult.h"

#include <QObject>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace MrSpawner {

/**
 * @brief The ProtocolType enum
 *
 * The network protocols the agent can use to communicate with an AI model.
 * The type is used by the agent to select the protocol for a request
 * (e.g. the local llama.cpp server for offline work, a cloud API for
 * hosted models).
 */
enum class ProtocolType {
    Unknown = 0,  //!< The protocol type is not specified
    LlamaCpp,     //!< The llama.cpp local model server protocol (HTTP server of a local model)
    Claude,       //!< The Anthropic Claude API protocol (cloud API)
    Gemini,       //!< The Google Gemini API protocol (cloud API)
    Gpt           //!< The OpenAI GPT API protocol (cloud API)
};

/**
 * @brief The INetworkProtocol interface
 *
 * The base interface of all network protocols the agent uses to communicate
 * with an AI model. A protocol wraps one of the supported transports
 * (see ProtocolType): the local llama.cpp model server, the Anthropic Claude
 * API, the Google Gemini API or the OpenAI GPT API. The protocol is described
 * by its name, a description for the agent and its JSON configuration
 * (endpoint, API key, model, ...), and answers model queries either
 * synchronously (query) or asynchronously (send, the streamed response
 * chunks are announced through the response signal).
 *
 * The Core module provides the concrete protocol implementations of this
 * interface.
 *
 * INetworkProtocol is a QObject, the Qt base class of the project:
 * long-running requests report their progress to the agent through the
 * progress signal, streamed response chunks are delivered through the
 * response signal and connection problems through the connectionError signal.
 */
class INTERFACES_EXPORT INetworkProtocol : public QObject {
    Q_OBJECT
public:
    virtual ~INetworkProtocol() = default;

    /**
     * @brief type the network protocol type of the protocol
     * @return the protocol type, one of the ProtocolType values
     */
    virtual ProtocolType type() const = 0;

    /**
     * @brief name the unique name of the protocol in the protocol registry
     * @return the protocol name, e.g. "llama_cpp"
     */
    virtual QString name() const = 0;

    /**
     * @brief displayName a short human readable name of the protocol
     * @return the display name, defaults to name()
     */
    virtual QString displayName() const {
        return name();
    }

    /**
     * @brief description the description of the protocol that is shown to the agent
     * @return the protocol description
     */
    virtual QString description() const = 0;

    /**
     * @brief configuration the current configuration of the protocol
     * @return the JSON configuration of the protocol (endpoint, API key, model, ...)
     */
    virtual QJsonObject configuration() const {
        return QJsonObject();
    }

    /**
     * @brief configure applies a new configuration to the protocol
     * @param configuration the new JSON configuration (endpoint, API key, model, ...)
     * @return true when the configuration was accepted
     */
    virtual bool configure(const QJsonObject &configuration) {
        return false;
    }

    /**
     * @brief models the models the protocol can query
     * @return the list of available model names
     */
    virtual QStringList models() const {
        return QStringList();
    }

    /**
     * @brief activeModel the model that is used for new queries
     * @return the active model name, empty when the protocol has no model selection
     */
    virtual QString activeModel() const {
        return QString();
    }

    /**
     * @brief selectModel selects the model that is used for new queries
     * @param model the model name to select
     * @return true when the model is available and was selected
     */
    virtual bool selectModel(const QString &model) {
        return false;
    }

    /**
     * @brief connect connects the protocol to the model provider.
     * The default implementation does nothing and reports success;
     * protocols that open a network connection (e.g. the llama.cpp server)
     * override it to establish the connection.
     * @return the connection result
     */
    virtual ToolResult connect() {
        return ToolResult();
    }

    /**
     * @brief disconnect disconnects the protocol from the model provider
     * @return the disconnection result
     */
    virtual ToolResult disconnect() {
        return ToolResult();
    }

    /**
     * @brief isConnected true if the protocol is currently connected to the model provider
     * @return true when the protocol is connected
     */
    virtual bool isConnected() const {
        return false;
    }

    /**
     * @brief contextTokensUsed the number of tokens the current context window uses
     * @return the number of tokens used in the context window of the model
     *         (the prompt tokens prefilled for the last model query plus the
     *         tokens it generated - the agent resends the whole conversation
     *         with every query, so the last query carries the used window),
     *         0 when the protocol does not report it
     */
    virtual qint64 contextTokensUsed() const {
        return 0;
    }

    /**
     * @brief contextTokensAvailable the total number of the context tokens available
     * @return the total number of tokens of the context window of the model,
     *         0 when the protocol does not report it
     */
    virtual qint64 contextTokensAvailable() const {
        return 0;
    }

    /**
     * @brief tokensGenerated the total number of tokens generated by the model
     * @return the total number of the tokens the model generated in the
     *         current work session (the sum of the generated tokens of every
     *         model query of the session), 0 when the protocol does not
     *         report it
     */
    virtual qint64 tokensGenerated() const {
        return 0;
    }

    /**
     * @brief tokensPrefilled the total number of tokens prefilled for the model
     * @return the total number of the tokens prefilled for the model in the
     *         current work session (the sum of the prompt tokens of every
     *         model query of the session), 0 when the protocol does not
     *         report it
     */
    virtual qint64 tokensPrefilled() const {
        return 0;
    }

    /**
     * @brief query sends a model query and waits for the complete answer
     * @param request the model query request; the parameters carry the query
     *        (e.g. "prompt", "system", "messages", "model")
     * @return the query result; the output is the model answer handed back
     *         to the agent, the error carries a failure message when the
     *         status is not Success
     */
    virtual ToolResult query(const ToolRequest &request) = 0;

    /**
     * @brief send sends a model query and returns immediately. The complete
     * answer is announced through the finished signal, streamed response
     * chunks through the response signal. The default implementation runs
     * query() synchronously and emits finished with its result; streaming
     * protocols override it.
     * @param request the model query request, see query()
     * @return the send result; an Error result when the query could not be
     *         started
     */
    virtual ToolResult send(const ToolRequest &request) {
        ToolResult result = query(request);
        emit finished(result);
        return result;
    }

    /**
     * @brief abort stops an in-flight model query.
     * The default implementation does nothing; protocols that run network
     * requests override it to stop the request. The method must be safe to
     * call before the query started, after it finished and multiple times.
     */
    virtual void abort() {
    }

    /**
     * @brief sessionStateSaved reports whether the saved inference state
     * of the context sessions is the current state of the last model query
     *
     * The sessions system of the agent runtime (issue #71, the review of
     * EndrII on issue #83): a model protocol that keeps the session state
     * of the agent (the llama.cpp protocol collects the state file the
     * /slots save endpoint of the service writes into the OWN session
     * store of the agent - the data directory of the context storage -
     * and writes the stored state back to the service on the restore of
     * the next query) saves the state of the slot after a successful
     * query. The agent stores the model fingerprint of the run in the
     * session state only while this report is true: a query whose state
     * save failed leaves the saved state of the session stale (the
     * protocol invalidates it), and the fingerprint of that run must not
     * mark the saved state as current (the review of EndrII on PR #77).
     *
     * The default implementation reports true: a protocol that does not
     * save a session state never marks the session state stale.
     * @return true when the last query saved the session state successfully
     *         or no session state save was needed
     */
    virtual bool sessionStateSaved() const {
        return true;
    }

    /**
     * @brief restoreSession attempts to restore the NATIVE session of the
     * model backend (the backend-agnostic sessions model of the review of
     * EndrII on issue #83)
     *
     * A session of the agent runtime is a session id (a string key) paired
     * with its state in the context storage of the agent: the MESSAGE
     * HISTORY of the session - the full context of the model - is the
     * single source of truth of the session, and the native session of the
     * backend (the state the backend keeps on its side, e.g. the KV cache
     * of a llama.cpp server) is strictly an OPTIMIZATION of it. The backend
     * is never the source of truth: switching the model backend always
     * continues the session from the message history stored in the context
     * storage.
     *
     * The agent calls this method when it resumes a context session (before
     * the task of the run runs): the protocol checks whether the native
     * session of the backend with the stored backend session handle
     * (the "backend_session_id" of the session state) is still valid and
     * up to date on the backend and reuses it. When the backend does not
     * support the native session restore (the handle is empty, unknown or
     * stale), the protocol reports "not restored" (false, the safe
     * fallback of the contract) and the agent starts a new native session:
     * it loads the message history of the session from the context storage
     * into it (the cold start path sends the context with the task of the
     * run).
     * @param sessionId the id of the context session of the agent
     * @param backendSessionId the backend session handle stored in the
     *        session state of the session (empty when the backend of the
     *        session reported no native session handle yet)
     * @return true when the native session of the backend was restored
     *         (reused), false when it was NOT restored (the agent falls
     *         back to the message history of the context storage)
     */
    virtual bool restoreSession(const QString &sessionId,
                                const QString &backendSessionId) = 0;

    /**
     * @brief backendSessionId the handle of the native session of the model
     * backend (the backend-agnostic sessions model of the review of
     * EndrII on issue #83)
     *
     * The handle of the state the backend keeps on its side for the session
     * of the agent (e.g. the session id of a stateful model API). The agent
     * stores it in the session state of the context storage (the commit
     * step of the run, when the handle is not empty) and hands it back to
     * restoreSession() when the session is resumed. The default
     * implementation reports no handle: a backend that keeps no restorable
     * session state (the llama.cpp server keeps the state of its slots in
     * its memory only) reports the empty handle, so the sessions continue
     * from the message history of the context storage.
     * @return the backend session handle, empty when the backend keeps no
     *         native session (or the protocol reports none)
     */
    virtual QString backendSessionId() const {
        return QString();
    }

signals:
    /**
     * @brief progress reports a progress message of an in-flight model query
     * @param message the progress message, e.g. the current step of the query
     */
    void progress(const QString &message);

    /**
     * @brief response a streamed chunk of the model answer arrived
     * @param chunk the streamed text chunk of the model answer
     */
    void response(const QString &chunk);

    /**
     * @brief reasoning a chunk of the model reasoning arrived
     * @param chunk the streamed text chunk of the model reasoning
     *        (the chain of thought of the model)
     *
     * The reasoning chunks are the live reasoning output of a reasoning
     * model (the chain of thought it produces before its answer), reported
     * by the protocols that stream their model queries (the llama.cpp
     * protocol of the project reports the reasoning of the llama.cpp
     * server). The host of the protocol displays them as a separate section
     * of the run (before the final answer of the model); the answer chunks
     * themselves are reported through the response signal.
     */
    void reasoning(const QString &chunk);

    /**
     * @brief finished the asynchronous model query started by send() finished
     * @param result the query result with the complete model answer
     */
    void finished(const ToolResult &result);

    /**
     * @brief connectionError an error occurred during the protocol connection
     * @param error the error message
     */
    void connectionError(const QString &error);

protected:
    explicit INetworkProtocol(QObject *parent = nullptr) : QObject(parent) {
    }
};

}

#endif // INTERFACES_INETWORKPROTOCOL_H

