//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_REASONINGLEVEL_H
#define INTERFACES_REASONINGLEVEL_H

#include <QString>
#include <QStringList>

namespace MrSpawner {

/**
 * @brief The ReasoningLevel enum
 *
 * The abstract reasoning levels of the model queries of the agent
 * (issue #61): a unified, protocol independent selection of the depth of
 * the reasoning (the thinking) of the AI model, resolved by the network
 * protocol against the reasoning levels the active model actually
 * supports (the llama.cpp protocol resolves it against the reasoning
 * effort levels its model server exposes for the active model/template):
 *
 * - Off: the reasoning of the queries is disabled;
 * - Low: the weakest (lowest) reasoning level the model exposes;
 * - Middle: the level closest to the arithmetic mean of the reasoning
 *   levels the model exposes (the default);
 * - Maximum: the strongest (highest) reasoning level the model exposes.
 *
 * The enum is a plain header contract (no QObject, no metatable): the
 * consumers (the executable, the plugins, the host applications) use the
 * inline conversion helpers below and never store the enum in a
 * QVariant/signal of the Qt meta object system.
 */
enum class ReasoningLevel {
    Off,     //!< the reasoning of the model queries is disabled
    Low,     //!< the weakest (lowest) reasoning level the model exposes
    Middle,  //!< the level closest to the arithmetic mean of the model levels (the default)
    Maximum  //!< the strongest (highest) reasoning level the model exposes
};

/**
 * @brief DefaultReasoningLevel the default abstract reasoning level of
 *  the model queries of the agent: Middle (the level closest to the
 *  arithmetic mean of the reasoning levels the model exposes).
 */
inline constexpr ReasoningLevel DefaultReasoningLevel = ReasoningLevel::Middle;

/**
 * @brief reasoningLevelNames the names of the abstract reasoning levels
 *  (the setting values of the plugins and the command line values of the
 *  agent): "off", "low", "middle" and "maximum".
 * @return the names of the four reasoning levels
 */
inline QStringList reasoningLevelNames() {
    return {QStringLiteral("off"), QStringLiteral("low"),
            QStringLiteral("middle"), QStringLiteral("maximum")};
}

/**
 * @brief reasoningLevelToString the name of an abstract reasoning level
 * @param level the reasoning level
 * @return "off", "low", "middle" or "maximum"
 */
inline QString reasoningLevelToString(ReasoningLevel level) {
    switch (level) {
    case ReasoningLevel::Off:
        return QStringLiteral("off");
    case ReasoningLevel::Low:
        return QStringLiteral("low");
    case ReasoningLevel::Middle:
        return QStringLiteral("middle");
    case ReasoningLevel::Maximum:
        return QStringLiteral("maximum");
    }

    return QStringLiteral("middle");
}

/**
 * @brief reasoningLevelFromString parses the name of an abstract reasoning
 *  level (the value of the reasoning level setting of a plugin, of the
 *  -reasoning option of the agent or of the JSON configuration of a
 *  protocol): the name is case-insensitive and is trimmed; "medium" is
 *  accepted as the alias of "middle" (the llama.cpp reasoning effort scale
 *  names the middle level "medium").
 * @param value the name of the reasoning level
 * @param level the parsed reasoning level (assigned on success)
 * @return true when the value is one of the four reasoning levels
 */
inline bool reasoningLevelFromString(const QString &value, ReasoningLevel *level) {
    const QString normalized = value.trimmed().toLower();

    if (normalized == QLatin1String("off")) {
        if (level != nullptr) {
            *level = ReasoningLevel::Off;
        }
        return true;
    }

    if (normalized == QLatin1String("low")) {
        if (level != nullptr) {
            *level = ReasoningLevel::Low;
        }
        return true;
    }

    if (normalized == QLatin1String("middle") || normalized == QLatin1String("medium")) {
        if (level != nullptr) {
            *level = ReasoningLevel::Middle;
        }
        return true;
    }

    if (normalized == QLatin1String("maximum")) {
        if (level != nullptr) {
            *level = ReasoningLevel::Maximum;
        }
        return true;
    }

    return false;
}

}

#endif // INTERFACES_REASONINGLEVEL_H