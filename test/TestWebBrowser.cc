/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#ifndef __APPLE__ // macOS opens the browser with "open -a"

#include <sys/wait.h>
#include <chrono>
#include <fstream>
#include <thread>

#include "CommonTestUtilities.h"
#include "Main/WebBrowser.h"
#include "Util/FileSystem.h"

using namespace carta;

class WebBrowserTest : public ::testing::Test {
protected:
    fs::path _old_folder = fs::current_path();
    std::string _old_path = getenv("PATH");
    fs::path _folder = TestRoot() / "test_web_browser";

    void SetUp() override {
        MakeBrowser("installed");
        MakeBrowser("launch");
        fs::current_path(_folder / "launch");
        setenv("PATH", ((_folder / "installed").string() + ":" + _old_path).c_str(), 1);
    }

    void TearDown() override {
        setenv("PATH", _old_path.c_str(), 1);
        fs::current_path(_old_folder);
        fs::remove_all(_folder);
    }

    // Make a program that only leaves a file with its own name and ".ran" added
    void MakeBrowser(const std::string& folder) {
        fs::create_directories(_folder / folder);
        auto program = _folder / folder / "some-browser";
        std::ofstream(program) << "#!/bin/sh\ntouch \"" << program.string() << ".ran\"\n";
        fs::permissions(program, fs::perms::owner_all);
    }

    bool HasRun(const std::string& folder) {
        return fs::exists(_folder / folder / "some-browser.ran");
    }

    void WaitForBrowser() {
        for (int i = 0; i < 500 && !HasRun("installed") && !HasRun("launch"); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
};

TEST_F(WebBrowserTest, BareNameIsOnlyLookedUpInPath) {
    WebBrowser browser("http://localhost", "some-browser");
    WaitForBrowser();
    EXPECT_TRUE(HasRun("installed"));
    EXPECT_FALSE(HasRun("launch"));
}

TEST_F(WebBrowserTest, PathWithSlashIsUsedAsGiven) {
    WebBrowser browser("http://localhost", "./some-browser");
    WaitForBrowser();
    EXPECT_TRUE(HasRun("launch"));
    EXPECT_FALSE(HasRun("installed"));
}

TEST_F(WebBrowserTest, LeavesNoZombieProcess) {
    WebBrowser browser("http://localhost", "some-browser");
    WaitForBrowser();
    EXPECT_EQ(waitpid(-1, nullptr, WNOHANG), -1);
    EXPECT_EQ(errno, ECHILD);
}

#endif // __APPLE__
