/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_MAIN_RUNTIMEFILE_H_
#define CARTA_SRC_MAIN_RUNTIMEFILE_H_

#include <atomic>
#include <chrono>
#include <climits>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "Util/FileSystem.h"

namespace carta {

// A file that tells scripts on this computer how to connect to the backend.
// It is <directory>/<pid>.json, and it is removed when the backend exits.
class RuntimeFile {
public:
    struct Contents {
        int pid = 0;
        std::string hostname;
        std::string started_at;
        std::string url;
        int port = 0;
        std::string url_prefix;
        std::string token;
        std::string version;
        std::string backend_platform;
        std::string wsl_distribution; // empty when the backend does not run in WSL
        std::string top_level_folder;
        std::string starting_folder;
        std::string boot_id;
    };

    struct SessionEntry {
        uint32_t session_id;
        std::string connected_at;
    };

    RuntimeFile(const fs::path& directory, const Contents& contents);

    // Writes the file with the current sessions. Logs a warning and returns false if it fails.
    bool Write();
    // Writes the file with these sessions. Does nothing after Remove.
    void SetSessions(const std::vector<SessionEntry>& sessions);
    // Removes the file. Later writes do nothing. Safe to call in a signal handler.
    void Remove();

    fs::path Path() const;

    // Removes files of this host that were left by a backend which did not exit normally:
    // files from an earlier boot, files of a process which no longer exists, and old temporary files.
    static void RemoveStaleFiles(const fs::path& directory, const std::string& hostname, const std::string& boot_id);

    // The file removed by RemoveCurrent, for example when the backend exits
    static void SetCurrent(RuntimeFile* runtime_file);
    static void RemoveCurrent();

    // The URL that a client on this computer uses for the backend
    static std::string LocalUrl(const std::string& host, int port, const std::string& url_prefix);
    static std::string Hostname();
    // An ID that changes when the computer, or WSL, restarts. Empty if it is not available.
    static std::string BootId();
    // "macos", "linux" or "wsl"
    static std::string BackendPlatform();
    static std::string WslDistribution();
    static std::string UtcTimestamp(std::chrono::system_clock::time_point time);

private:
    bool WriteLocked();

    fs::path _directory;
    Contents _contents;
    std::vector<SessionEntry> _sessions;
    std::mutex _mutex;
    std::atomic<bool> _removed;
    // A copy of the path, because the signal handler cannot use fs::path
    char _path[PATH_MAX];

    static std::atomic<RuntimeFile*> _current;
};

} // namespace carta

#endif // CARTA_SRC_MAIN_RUNTIMEFILE_H_
