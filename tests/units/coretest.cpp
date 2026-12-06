//
// Copyright (C) 2020-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#include "coretest.h"

#include <Core/core.h>

void CoreTest::test() {
    coreInit();
    coreVersion();
}

void CoreTest::coreInit() {
    QVERIFY(MrSpawner::init());
}

void CoreTest::coreVersion() {
    QVERIFY(!MrSpawner::version().empty());
}
