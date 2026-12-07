/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "Exit.h"

#include <signal.h>
#include <cstdlib>

#include "Logger/Logger.h"
#include "RuntimeFile.h"
#include "ThreadManager/ThreadManager.h"

namespace carta {

static void OnExitSignal(int signal) {
    // Remove the runtime file first: logging or stopping the threads can take longer than the app waits
    RuntimeFile::RemoveCurrent();
    spdlog::info("Exiting backend.");
    ExitBackend(0);
}

void InstallExitHandlers() {
    struct sigaction exit_handler;
    exit_handler.sa_handler = OnExitSignal;
    exit_handler.sa_mask = ExitSignals();
    exit_handler.sa_flags = 0;
    // The desktop apps stop the backend with SIGTERM
    sigaction(SIGINT, &exit_handler, nullptr);
    sigaction(SIGTERM, &exit_handler, nullptr);

    // A write to a closed pipe, such as the output of a desktop app which has quit, fails instead of killing the backend
    signal(SIGPIPE, SIG_IGN);
}

sigset_t ExitSignals() {
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    sigaddset(&signals, SIGALRM);
    return signals;
}

void ExitBackend(int status) {
    RuntimeFile::RemoveCurrent();
    ThreadManager::ExitEventHandlingThreads();
    logger::FlushLogFile();
    exit(status);
}

} // namespace carta
