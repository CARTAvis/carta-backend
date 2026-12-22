/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "RuntimeFile.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#if __APPLE__
#include <sys/sysctl.h>
#endif

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>

#include <nlohmann/json.hpp>

#include "Logger/Logger.h"

namespace carta {

std::atomic<RuntimeFile*> RuntimeFile::_current(nullptr);

RuntimeFile::RuntimeFile(const fs::path& directory, const Contents& contents)
    : _directory(directory), _contents(contents), _removed(false) {
    auto path = Path().string();
    if (path.size() < sizeof(_path)) {
        strcpy(_path, path.c_str());
    } else {
        _path[0] = '\0';
    }
}

fs::path RuntimeFile::Path() const {
    return _directory / (std::to_string(_contents.pid) + ".json");
}

bool RuntimeFile::Write() {
    std::unique_lock<std::mutex> lock(_mutex);
    return WriteLocked();
}

void RuntimeFile::SetSessions(const std::vector<SessionEntry>& sessions) {
    std::unique_lock<std::mutex> lock(_mutex);
    _sessions = sessions;
    WriteLocked();
}

void RuntimeFile::Remove() {
    // Only async-signal-safe calls here
    _removed = true;
    if (_path[0]) {
        unlink(_path);
    }
}

static std::string ToJson(const RuntimeFile::Contents& contents, const std::vector<RuntimeFile::SessionEntry>& session_entries) {
    nlohmann::ordered_json wsl_distribution;
    if (!contents.wsl_distribution.empty()) {
        wsl_distribution = contents.wsl_distribution;
    }
    auto sessions = nlohmann::ordered_json::array();
    for (const auto& session : session_entries) {
        sessions.push_back({{"session_id", session.session_id}, {"connected_at", session.connected_at}});
    }
    nlohmann::ordered_json json = {
        {"schema_version", 1},
        {"pid", contents.pid},
        {"hostname", contents.hostname},
        {"started_at", contents.started_at},
        {"url", contents.url},
        {"port", contents.port},
        {"url_prefix", contents.url_prefix},
        {"token", contents.token},
        {"version", contents.version},
        {"backend_platform", contents.backend_platform},
        {"wsl_distribution", wsl_distribution},
        {"top_level_folder", contents.top_level_folder},
        {"starting_folder", contents.starting_folder},
        {"boot_id", contents.boot_id},
        {"sessions", sessions},
    };
    // A folder name can have bytes which are not UTF-8
    return json.dump(4, ' ', false, nlohmann::ordered_json::error_handler_t::replace) + "\n";
}

bool RuntimeFile::WriteLocked() {
    if (_removed) {
        return false;
    }

    // Remove could not remove a file with a longer path
    auto path = Path();
    if (!_path[0]) {
        spdlog::warn("Could not write the runtime file {}: the path is too long", path.string());
        return false;
    }

    std::error_code error;
    fs::create_directories(_directory, error);
    if (!error) {
        fs::permissions(_directory, fs::perms::owner_all, fs::perm_options::replace, error);
    }
    if (error) {
        spdlog::warn("Could not create the runtime file folder {}: {}", _directory.string(), error.message());
        return false;
    }

    // Write a temporary file and rename it, so that a reader never sees a partly written file
    auto temp_path = path;
    temp_path += ".tmp";
    std::string text;
    try {
        text = ToJson(_contents, _sessions);
    } catch (const std::exception& e) {
        spdlog::warn("Could not write the runtime file {}: {}", path.string(), e.what());
        return false;
    }
    int error_number = 0;
    int fd = open(temp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (fd < 0) {
        error_number = errno;
    } else {
        if (fchmod(fd, S_IRUSR | S_IWUSR) != 0) {
            error_number = errno;
        }
        size_t written = 0;
        while (!error_number && written < text.size()) {
            auto count = write(fd, text.data() + written, text.size() - written);
            if (count < 0 && errno == EINTR) {
                continue;
            }
            if (count <= 0) {
                error_number = count < 0 ? errno : EIO;
            } else {
                written += count;
            }
        }
        if (close(fd) != 0 && !error_number) {
            error_number = errno;
        }
    }

    if (!error_number && !_removed && rename(temp_path.c_str(), path.c_str()) != 0) {
        error_number = errno;
    }
    if (error_number || _removed) {
        unlink(temp_path.c_str());
    }
    if (error_number) {
        spdlog::warn("Could not write the runtime file {}: {}", path.string(), strerror(error_number));
        return false;
    }

    // If the backend started to exit during the rename, the file must not stay
    if (_removed) {
        unlink(path.c_str());
        return false;
    }
    return true;
}

static bool ProcessExists(int pid) {
    return pid > 0 && (kill(pid, 0) == 0 || errno == EPERM);
}

// Returns the pid in a name like "<pid><suffix>", or -1
static int PidInName(const std::string& name, const std::string& suffix) {
    if (name.size() <= suffix.size() || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) {
        return -1;
    }
    auto digits = name.substr(0, name.size() - suffix.size());
    if (digits.size() > 9 || !std::all_of(digits.begin(), digits.end(), [](char c) { return isdigit(static_cast<unsigned char>(c)); })) {
        return -1;
    }
    return std::stoi(digits);
}

void RuntimeFile::RemoveStaleFiles(const fs::path& directory, const std::string& hostname, const std::string& boot_id) {
    std::error_code error;
    if (!fs::is_directory(directory, error)) {
        return;
    }

    auto now = fs::file_time_type::clock::now();
    fs::directory_iterator end;
    for (fs::directory_iterator entry(directory, error); !error && entry != end; entry.increment(error)) {
        const auto path = entry->path();
        const auto name = path.filename().string();
        std::error_code file_error;

        // A backend which exited while it wrote the file leaves a temporary file
        if (PidInName(name, ".json.tmp") >= 0) {
            auto modified = fs::last_write_time(path, file_error);
            if (!file_error && now - modified > std::chrono::minutes(1)) {
                fs::remove(path, file_error);
            }
            continue;
        }

        int pid = PidInName(name, ".json");
        if (pid < 0 || pid == getpid()) {
            continue;
        }

        std::ifstream file(path);
        auto contents = nlohmann::json::parse(file, nullptr, false);
        if (!contents.is_object() || !contents.contains("hostname") || !contents["hostname"].is_string() || !contents.contains("pid") ||
            contents["pid"] != pid) {
            continue;
        }

        // The home folder can be shared with other hosts, whose processes cannot be checked
        if (contents["hostname"].get<std::string>() != hostname) {
            continue;
        }

        // After a restart, a process with the same pid can be another program
        std::string file_boot_id;
        if (contents.contains("boot_id") && contents["boot_id"].is_string()) {
            file_boot_id = contents["boot_id"].get<std::string>();
        }
        bool other_boot = !boot_id.empty() && !file_boot_id.empty() && file_boot_id != boot_id;

        if (other_boot || !ProcessExists(pid)) {
            spdlog::debug("Removing the stale runtime file {}", path.string());
            fs::remove(path, file_error);
        }
    }
}

void RuntimeFile::SetCurrent(RuntimeFile* runtime_file) {
    _current = runtime_file;
}

void RuntimeFile::RemoveCurrent() {
    // Only async-signal-safe calls here
    auto* runtime_file = _current.load();
    if (runtime_file) {
        runtime_file->Remove();
    }
}

std::string RuntimeFile::LocalUrl(const std::string& host, int port, const std::string& url_prefix) {
    std::string url_host = host;
    if (host.empty() || host == "0.0.0.0" || host == "127.0.0.1") {
        // On Windows, "localhost" can take seconds to reach a backend in WSL
        url_host = "127.0.0.1";
    } else if (host.find(':') != std::string::npos) {
        url_host = "[" + host + "]";
    }
    return "http://" + url_host + ":" + std::to_string(port) + url_prefix;
}

std::string RuntimeFile::Hostname() {
    char name[256] = {};
    if (gethostname(name, sizeof(name) - 1) != 0) {
        return "";
    }
    return name;
}

std::string RuntimeFile::BootId() {
    std::string boot_id;
#if __APPLE__
    char buffer[64] = {};
    size_t size = sizeof(buffer) - 1;
    if (sysctlbyname("kern.bootsessionuuid", buffer, &size, nullptr, 0) == 0) {
        boot_id = buffer;
    }
#else
    std::ifstream file("/proc/sys/kernel/random/boot_id");
    std::getline(file, boot_id);
#endif
    while (!boot_id.empty() && isspace(static_cast<unsigned char>(boot_id.back()))) {
        boot_id.pop_back();
    }
    return boot_id;
}

std::string RuntimeFile::BackendPlatform() {
#if __APPLE__
    return "macos";
#else
    return WslDistribution().empty() ? "linux" : "wsl";
#endif
}

std::string RuntimeFile::WslDistribution() {
    auto name = getenv("WSL_DISTRO_NAME");
    return name ? name : "";
}

std::string RuntimeFile::UtcTimestamp(std::chrono::system_clock::time_point time) {
    auto seconds = std::chrono::system_clock::to_time_t(time);
    std::tm utc;
    gmtime_r(&seconds, &utc);
    char text[32];
    strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return text;
}

} // namespace carta
