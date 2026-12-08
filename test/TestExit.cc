/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "Util/FileSystem.h"

extern char** environ;

// These tests start the backend executable and stop it with a signal
class ExitTest : public ::testing::Test {
public:
    void SetUp() override {
        // The backend writes to the user folder in HOME, so HOME is a temporary folder
        _home = fs::temp_directory_path() / ("carta-exit-test-" + std::to_string(getpid()));
        fs::create_directories(_home);
    }

    void TearDown() override {
        if (_pid > 0) {
            kill(_pid, SIGKILL);
            waitpid(_pid, nullptr, 0);
        }
        if (_stdout_fd >= 0) {
            close(_stdout_fd);
        }
        std::error_code error;
        fs::remove_all(_home, error);
    }

    // A port to start from. Another process can take it before the backend does, so the backend gets a range of ports.
    static int FreePort() {
        int port = 20000;
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        socklen_t length = sizeof(address);
        if (fd >= 0 && bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
            getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) == 0) {
            port = ntohs(address.sin_port);
        }
        if (fd >= 0) {
            close(fd);
        }
        return std::min(port, 65435);
    }

    // Starts the backend and waits until it listens. Its output goes to _stdout_fd.
    void StartBackend(const std::vector<std::string>& extra_args = {}) {
        // Configuration files could change the options. The initial timeout ends the backend if the test is killed.
        int port = FreePort();
        std::vector<std::string> args = {CARTA_BACKEND_EXECUTABLE, "--no_log", "--no_browser", "--no_frontend", "--no_database",
            "--no_system_config", "--no_user_config", "--initial_timeout", "120", "--host", "127.0.0.1", "--port",
            std::to_string(port) + "," + std::to_string(port + 100), "--top_level_folder", _home.string(), _home.string()};
        args.insert(args.end(), extra_args.begin(), extra_args.end());
        std::vector<char*> argv;
        for (auto& arg : args) {
            argv.push_back(arg.data());
        }
        argv.push_back(nullptr);

        std::string home = "HOME=" + _home.string();
        std::vector<char*> envp;
        for (char** variable = environ; *variable; ++variable) {
            if (strncmp(*variable, "HOME=", 5) != 0) {
                envp.push_back(*variable);
            }
        }
        envp.push_back(home.data());
        envp.push_back(nullptr);

        int pipe_fds[2];
        ASSERT_EQ(pipe(pipe_fds), 0);
        _pid = fork();
        ASSERT_GE(_pid, 0);
        if (_pid == 0) {
            dup2(pipe_fds[1], STDOUT_FILENO);
            close(pipe_fds[0]);
            close(pipe_fds[1]);
            execve(argv[0], argv.data(), envp.data());
            _exit(127);
        }
        close(pipe_fds[1]);
        _stdout_fd = pipe_fds[0];

        std::string output;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (output.find("Listening on port") == std::string::npos) {
            auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            ASSERT_GT(remaining, 0) << "The backend did not start. Output:\n" << output;
            pollfd poll_fd = {_stdout_fd, POLLIN, 0};
            if (poll(&poll_fd, 1, remaining) > 0) {
                char buffer[4096];
                ssize_t count = read(_stdout_fd, buffer, sizeof(buffer));
                ASSERT_GT(count, 0) << "The backend exited before it listened. Output:\n" << output;
                output.append(buffer, count);
            }
        }
    }

    // Waits for the backend to end and returns its wait status
    int WaitForExit() {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        int status = 0;
        while (std::chrono::steady_clock::now() < deadline) {
            if (waitpid(_pid, &status, WNOHANG) == _pid) {
                _pid = -1;
                return status;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        ADD_FAILURE() << "The backend did not exit";
        return -1;
    }

    // The runtime file of the backend in the user folder, which has a different name in some builds
    fs::path FindRuntimeFile() {
        auto name = std::to_string(_pid) + ".json";
        for (auto& entry : fs::recursive_directory_iterator(_home)) {
            if (entry.path().filename() == name && entry.path().parent_path().filename() == "runtime") {
                return entry.path();
            }
        }
        return {};
    }

protected:
    fs::path _home;
    pid_t _pid = -1;
    int _stdout_fd = -1;
};

TEST_F(ExitTest, SigtermExitsNormally) {
    ASSERT_NO_FATAL_FAILURE(StartBackend());
    kill(_pid, SIGTERM);
    int status = WaitForExit();
    ASSERT_TRUE(WIFEXITED(status)) << "Ended by signal " << (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST_F(ExitTest, SigintExitsNormallyAfterOutputIsClosed) {
    ASSERT_NO_FATAL_FAILURE(StartBackend());
    // Like a desktop app which has quit: the backend writes "Exiting backend." to a closed pipe
    close(_stdout_fd);
    _stdout_fd = -1;
    kill(_pid, SIGINT);
    int status = WaitForExit();
    ASSERT_TRUE(WIFEXITED(status)) << "Ended by signal " << (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST_F(ExitTest, SigtermRemovesRuntimeFile) {
    ASSERT_NO_FATAL_FAILURE(StartBackend({"--enable_scripting"}));
    auto path = FindRuntimeFile();
    ASSERT_FALSE(path.empty()) << "No runtime file";
    std::ifstream file(path);
    auto contents = nlohmann::json::parse(file);
    EXPECT_EQ(contents["pid"], _pid);
    EXPECT_EQ(contents["url"], "http://127.0.0.1:" + std::to_string(contents["port"].get<int>()));
    kill(_pid, SIGTERM);
    int status = WaitForExit();
    EXPECT_TRUE(WIFEXITED(status));
    EXPECT_FALSE(fs::exists(path));
}

TEST_F(ExitTest, NoRuntimeFileWithoutScripting) {
    ASSERT_NO_FATAL_FAILURE(StartBackend());
    EXPECT_TRUE(FindRuntimeFile().empty());
}

TEST_F(ExitTest, NoRuntimeFileInControllerDeployment) {
    ASSERT_NO_FATAL_FAILURE(StartBackend({"--enable_scripting", "--controller_deployment"}));
    EXPECT_TRUE(FindRuntimeFile().empty());
}

TEST_F(ExitTest, NoRuntimeFileInReadOnlyMode) {
    ASSERT_NO_FATAL_FAILURE(StartBackend({"--enable_scripting", "--read_only_mode"}));
    EXPECT_TRUE(FindRuntimeFile().empty());
}
