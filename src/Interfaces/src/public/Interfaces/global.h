//
// Copyright (C) 2026-2027 QuasarApp.
// Distributed under the GPLv3 software license, see the accompanying
// Everyone is permitted to copy and distribute verbatim copies
// of this license document, but changing it is not allowed.
//

#ifndef INTERFACES_GLOBAL_H
#define INTERFACES_GLOBAL_H

// The Interfaces module is built as a shared library: the mrspawner
// executable and the plugins of the project link it, so every class of the
// module is exported from the library (INTERFACES_LIBRARY, the library build
// itself) and imported by its consumers (the Windows dllimport branch).
//
// The import macro is REQUIRED on Windows for the Q_OBJECT classes of the
// module: without it the consumers of the library do not import the
// metaobject of the classes, the signal lookups of the project classes fail
// there ("QObject::connect: signal not found", "QSignalSpy: Null signal is
// not valid") while the same code works on Linux and macOS.
#if defined(INTERFACES_LIBRARY)
#  if defined(_WIN32) || defined(__CYGWIN__)
#    define INTERFACES_EXPORT __declspec(dllexport)
#  elif defined(__GNUC__)
#    define INTERFACES_EXPORT __attribute__((visibility("default")))
#  endif
#elif defined(_WIN32) || defined(__CYGWIN__)
#  define INTERFACES_EXPORT __declspec(dllimport)
#endif

#ifndef INTERFACES_EXPORT
#  define INTERFACES_EXPORT
#endif

#endif // INTERFACES_GLOBAL_H