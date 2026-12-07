/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_MAIN_EXIT_H_
#define CARTA_SRC_MAIN_EXIT_H_

#include <signal.h>

namespace carta {

// Exits the backend on SIGINT and SIGTERM, and ignores SIGPIPE.
void InstallExitHandlers();

// SIGINT, SIGTERM and SIGALRM. A handler which exits blocks them, so that another of them cannot interrupt the exit.
sigset_t ExitSignals();

// Removes the runtime file, stops the event handling threads, flushes the log file and exits the process.
[[noreturn]] void ExitBackend(int status);

} // namespace carta

#endif // CARTA_SRC_MAIN_EXIT_H_
