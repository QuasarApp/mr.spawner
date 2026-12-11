//
// Copyright (C) 2020-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "Core/core.h"
#include "Core/contextstorage.h"
#include "Core/pluginmanager.h"
#include "Core/toolmanager.h"

namespace MrSpawner {

bool init() {
    return true;
}

std::string version() {
    return CORE_VERSION;
}

}
