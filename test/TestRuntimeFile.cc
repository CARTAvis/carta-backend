/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <fstream>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "Main/RuntimeFile.h"

using carta::RuntimeFile;

class RuntimeFileTest : public ::testing::Test {
public:
    void SetUp() override {
        _directory = fs::temp_directory_path() / ("carta-runtime-file-test-" + std::to_string(getpid())) / "runtime";
        fs::remove_all(_directory.parent_path());
    }

    void TearDown() override {
        for (auto pid : _children) {
            kill(pid, SIGKILL);
            waitpid(pid, nullptr, 0);
        }
        RuntimeFile::SetCurrent(nullptr);
        std::error_code error;
        fs::remove_all(_directory.parent_path(), error);
    }

    static RuntimeFile::Contents ExampleContents() {
        RuntimeFile::Contents contents;
        contents.pid = getpid();
        contents.hostname = "test-host";
        contents.started_at = "2026-12-08T01:00:00Z";
        contents.url = "http://127.0.0.1:3002/prefix";
        contents.port = 3002;
        contents.url_prefix = "/prefix";
        contents.token = "secret";
        contents.version = "6.1.0-dev";
        contents.backend_platform = "linux";
        contents.top_level_folder = "/";
        contents.starting_folder = "/home/user";
        contents.boot_id = "boot-1";
        return contents;
    }

    static nlohmann::json ReadJson(const fs::path& path) {
        std::ifstream file(path);
        return nlohmann::json::parse(file);
    }

    void WriteFile(const std::string& name, const nlohmann::json& contents) {
        fs::create_directories(_directory);
        std::ofstream(_directory / name) << contents.dump();
    }

    // A pid which no process has
    static int DeadPid() {
        pid_t pid = fork();
        if (pid == 0) {
            _exit(0);
        }
        waitpid(pid, nullptr, 0);
        return pid;
    }

    // A pid of a process which runs until TearDown
    int LivePid() {
        pid_t pid = fork();
        if (pid == 0) {
            pause();
            _exit(0);
        }
        _children.push_back(pid);
        return pid;
    }

protected:
    fs::path _directory;
    std::vector<pid_t> _children;
};

TEST_F(RuntimeFileTest, WritesContents) {
    RuntimeFile runtime_file(_directory, ExampleContents());
    ASSERT_TRUE(runtime_file.Write());

    auto path = _directory / (std::to_string(getpid()) + ".json");
    EXPECT_EQ(runtime_file.Path(), path);
    auto contents = ReadJson(path);
    EXPECT_EQ(contents["schema_version"], 1);
    EXPECT_EQ(contents["pid"], getpid());
    EXPECT_EQ(contents["hostname"], "test-host");
    EXPECT_EQ(contents["started_at"], "2026-12-08T01:00:00Z");
    EXPECT_EQ(contents["url"], "http://127.0.0.1:3002/prefix");
    EXPECT_EQ(contents["port"], 3002);
    EXPECT_EQ(contents["url_prefix"], "/prefix");
    EXPECT_EQ(contents["token"], "secret");
    EXPECT_EQ(contents["version"], "6.1.0-dev");
    EXPECT_EQ(contents["backend_platform"], "linux");
    EXPECT_TRUE(contents["wsl_distribution"].is_null());
    EXPECT_EQ(contents["top_level_folder"], "/");
    EXPECT_EQ(contents["starting_folder"], "/home/user");
    EXPECT_EQ(contents["boot_id"], "boot-1");
    EXPECT_EQ(contents["sessions"], nlohmann::json::array());

    // Only the user can read the file, because it has the token
    EXPECT_EQ(fs::status(_directory).permissions(), fs::perms::owner_all);
    EXPECT_EQ(fs::status(path).permissions(), fs::perms::owner_read | fs::perms::owner_write);
    EXPECT_EQ(std::distance(fs::directory_iterator(_directory), fs::directory_iterator()), 1);
}

TEST_F(RuntimeFileTest, WritesWslDistribution) {
    auto contents = ExampleContents();
    contents.backend_platform = "wsl";
    contents.wsl_distribution = "Ubuntu";
    RuntimeFile runtime_file(_directory, contents);
    ASSERT_TRUE(runtime_file.Write());
    EXPECT_EQ(ReadJson(runtime_file.Path())["wsl_distribution"], "Ubuntu");
}

TEST_F(RuntimeFileTest, SetSessionsRewritesFile) {
    RuntimeFile runtime_file(_directory, ExampleContents());
    ASSERT_TRUE(runtime_file.Write());

    runtime_file.SetSessions({{3000000000, "2026-12-08T01:00:05Z"}, {12, "2026-12-08T01:00:06Z"}});
    auto sessions = ReadJson(runtime_file.Path())["sessions"];
    ASSERT_EQ(sessions.size(), 2);
    EXPECT_EQ(sessions[0]["session_id"], 3000000000u);
    EXPECT_EQ(sessions[0]["connected_at"], "2026-12-08T01:00:05Z");
    EXPECT_EQ(sessions[1]["session_id"], 12);

    runtime_file.SetSessions({});
    EXPECT_EQ(ReadJson(runtime_file.Path())["sessions"], nlohmann::json::array());
}

TEST_F(RuntimeFileTest, RemoveStopsLaterWrites) {
    RuntimeFile runtime_file(_directory, ExampleContents());
    ASSERT_TRUE(runtime_file.Write());
    runtime_file.Remove();
    EXPECT_FALSE(fs::exists(runtime_file.Path()));

    // For example a session which disconnects while the backend exits
    runtime_file.SetSessions({{12, "2026-12-08T01:00:06Z"}});
    EXPECT_FALSE(runtime_file.Write());
    EXPECT_TRUE(fs::is_empty(_directory));
}

TEST_F(RuntimeFileTest, RemoveCurrent) {
    RuntimeFile::RemoveCurrent();

    RuntimeFile runtime_file(_directory, ExampleContents());
    ASSERT_TRUE(runtime_file.Write());
    RuntimeFile::SetCurrent(&runtime_file);
    RuntimeFile::RemoveCurrent();
    EXPECT_FALSE(fs::exists(runtime_file.Path()));
}

TEST_F(RuntimeFileTest, WritesNonUtf8Folder) {
    auto contents = ExampleContents();
    contents.starting_folder = "/data/caf\xe9";
    RuntimeFile runtime_file(_directory, contents);
    ASSERT_TRUE(runtime_file.Write());
    EXPECT_EQ(ReadJson(runtime_file.Path())["starting_folder"], "/data/caf\xef\xbf\xbd");
}

TEST_F(RuntimeFileTest, WriteFailsWithLongPath) {
    RuntimeFile runtime_file(_directory / std::string(PATH_MAX, 'a'), ExampleContents());
    EXPECT_FALSE(runtime_file.Write());
}

TEST_F(RuntimeFileTest, WriteFailsWithoutFolder) {
    // A file where the folder should be
    fs::create_directories(_directory.parent_path());
    std::ofstream(_directory) << "not a folder";
    RuntimeFile runtime_file(_directory, ExampleContents());
    EXPECT_FALSE(runtime_file.Write());
}

TEST_F(RuntimeFileTest, RemovesStaleFiles) {
    auto write = [&](int pid, const nlohmann::json& contents) {
        auto name = std::to_string(pid) + ".json";
        WriteFile(name, contents);
        return _directory / name;
    };
    int live_pid = LivePid();
    auto earlier_boot = write(live_pid, {{"hostname", "test-host"}, {"pid", live_pid}, {"boot_id", "boot-0"}});
    int dead_pid = DeadPid();
    auto exited = write(dead_pid, {{"hostname", "test-host"}, {"pid", dead_pid}, {"boot_id", "boot-1"}});
    live_pid = LivePid();
    auto running = write(live_pid, {{"hostname", "test-host"}, {"pid", live_pid}, {"boot_id", "boot-1"}});
    dead_pid = DeadPid();
    auto other_host = write(dead_pid, {{"hostname", "other-host"}, {"pid", dead_pid}, {"boot_id", "boot-0"}});
    dead_pid = DeadPid();
    auto exited_without_boot_id = write(dead_pid, {{"hostname", "test-host"}, {"pid", dead_pid}});
    live_pid = LivePid();
    auto running_without_boot_id = write(live_pid, {{"hostname", "test-host"}, {"pid", live_pid}});
    dead_pid = DeadPid();
    auto other_pid_inside = write(dead_pid, {{"hostname", "test-host"}, {"pid", dead_pid + 1}, {"boot_id", "boot-0"}});
    WriteFile("notes.json", {{"hostname", "test-host"}, {"pid", DeadPid()}, {"boot_id", "boot-0"}});
    std::ofstream(_directory / "1.json") << "{not json";
    WriteFile("2.json.tmp", {});
    WriteFile("3.json.tmp", {});
    fs::last_write_time(_directory / "2.json.tmp", fs::file_time_type::clock::now() - std::chrono::minutes(5));

    RuntimeFile::RemoveStaleFiles(_directory, "test-host", "boot-1");

    EXPECT_FALSE(fs::exists(earlier_boot));
    EXPECT_FALSE(fs::exists(exited));
    EXPECT_TRUE(fs::exists(running));
    EXPECT_TRUE(fs::exists(other_host));
    EXPECT_FALSE(fs::exists(exited_without_boot_id));
    EXPECT_TRUE(fs::exists(running_without_boot_id));
    // Not runtime files
    EXPECT_TRUE(fs::exists(other_pid_inside));
    EXPECT_TRUE(fs::exists(_directory / "notes.json"));
    EXPECT_TRUE(fs::exists(_directory / "1.json"));
    // A new temporary file can be in use
    EXPECT_FALSE(fs::exists(_directory / "2.json.tmp"));
    EXPECT_TRUE(fs::exists(_directory / "3.json.tmp"));
}

TEST_F(RuntimeFileTest, RemoveStaleFilesWithoutFolder) {
    RuntimeFile::RemoveStaleFiles(_directory, "test-host", "boot-1");
    EXPECT_FALSE(fs::exists(_directory));
}

TEST(RuntimeFileUtilTest, LocalUrl) {
    EXPECT_EQ(RuntimeFile::LocalUrl("", 3002, ""), "http://127.0.0.1:3002");
    EXPECT_EQ(RuntimeFile::LocalUrl("0.0.0.0", 3002, ""), "http://127.0.0.1:3002");
    EXPECT_EQ(RuntimeFile::LocalUrl("127.0.0.1", 3002, "/carta"), "http://127.0.0.1:3002/carta");
    EXPECT_EQ(RuntimeFile::LocalUrl("example.org", 3002, ""), "http://example.org:3002");
    EXPECT_EQ(RuntimeFile::LocalUrl("::1", 3002, ""), "http://[::1]:3002");
}

TEST(RuntimeFileUtilTest, UtcTimestamp) {
    EXPECT_EQ(RuntimeFile::UtcTimestamp(std::chrono::system_clock::time_point()), "1970-01-01T00:00:00Z");
    EXPECT_EQ(RuntimeFile::UtcTimestamp(std::chrono::system_clock::from_time_t(1796691600)), "2026-12-08T01:00:00Z");
}

TEST(RuntimeFileUtilTest, HostInformation) {
    EXPECT_FALSE(RuntimeFile::Hostname().empty());
    auto boot_id = RuntimeFile::BootId();
    EXPECT_FALSE(boot_id.empty());
    EXPECT_EQ(RuntimeFile::BootId(), boot_id);
#if __APPLE__
    EXPECT_EQ(RuntimeFile::BackendPlatform(), "macos");
#else
    EXPECT_EQ(RuntimeFile::BackendPlatform(), RuntimeFile::WslDistribution().empty() ? "linux" : "wsl");
#endif
}
