/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>
#include <cxxopts/cxxopts.hpp>

#include "CommonTestUtilities.h"
#include "HttpServer/HttpServer.h"
#include "Main/ProgramSettings.h"
#include "Util/Json.h"
#include "Util/String.h"

#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#define GTEST_COUT std::cerr << "[          ] [ DEBUG ]"

fs::path SettingsPath() {
    return TestRoot() / "data" / "settings";
}

class ProgramSettingsTest : public ::testing::Test {
public:
    carta::ProgramSettings default_settings;

    // Utility for converting vector of string values to
    static auto SettingsFromVector(std::vector<std::string> argVector) {
        std::vector<char*> cstrings;
        cstrings.reserve(argVector.size());

        for (auto& s : argVector) {
            cstrings.push_back(&s[0]);
        }

        carta::ProgramSettings settings;
        settings.ApplyCommandLineSettings(argVector.size(), cstrings.data());
        settings.PushFilePaths();
        return std::move(settings);
    }

    static auto SettingsFromString(const std::string& argString) {
        std::vector<std::string> argVector;

        std::string token;
        std::istringstream stream(argString);
        while (std::getline(stream, token, ' ')) {
            argVector.push_back(token);
        }
        return SettingsFromVector(argVector);
    }

    void SetUp() {
        working_directory = fs::current_path();
    }

    void TearDown() {
        fs::current_path(working_directory);
    }

    static void CheckConsistency(const ProgramSettings& p1, const ProgramSettings& p2) {
        EXPECT_TRUE(p1.version == p2.version);
        EXPECT_TRUE(p1.help == p2.help);
        if (!p1.port.empty() || !p2.port.empty()) {
            EXPECT_TRUE(p1.port == p2.port);
        }
        EXPECT_TRUE(p1.omp_thread_count == p2.omp_thread_count);
        EXPECT_TRUE(p1.event_thread_count == p2.event_thread_count);
        EXPECT_TRUE(p1.zarr_file_io_concurrency == p2.zarr_file_io_concurrency);
        EXPECT_TRUE(p1.zarr_data_copy_concurrency == p2.zarr_data_copy_concurrency);
        EXPECT_TRUE(p1.zarr_cache_pool_gib == p2.zarr_cache_pool_gib);
        EXPECT_TRUE(p1.fits_io_thread_count == p2.fits_io_thread_count);
        EXPECT_TRUE(p1.top_level_folder == p2.top_level_folder);
        EXPECT_TRUE(p1.starting_folder == p2.starting_folder);
        EXPECT_TRUE(p1.host == p2.host);
        if (!p1.files.empty() || !p2.files.empty()) {
            EXPECT_TRUE(p1.files == p2.files);
        }
        if (!p1.file_paths.empty() || !p2.file_paths.empty()) {
            EXPECT_TRUE(p1.file_paths == p2.file_paths);
        }
        EXPECT_TRUE(p1.frontend_folder == p2.frontend_folder);
        EXPECT_TRUE(p1.no_http == p2.no_http);
        EXPECT_TRUE(p1.no_frontend == p2.no_frontend);
        EXPECT_TRUE(p1.no_database == p2.no_database);
        EXPECT_TRUE(p1.no_runtime_config == p2.no_runtime_config);
        EXPECT_TRUE(p1.debug_no_auth == p2.debug_no_auth);
        EXPECT_TRUE(p1.no_browser == p2.no_browser);
        EXPECT_TRUE(p1.no_log == p2.no_log);
        EXPECT_TRUE(p1.log_performance == p2.log_performance);
        EXPECT_TRUE(p1.log_protocol_messages == p2.log_protocol_messages);
        EXPECT_TRUE(p1.verbosity == p2.verbosity);
        EXPECT_TRUE(p1.wait_time == p2.wait_time);
        EXPECT_TRUE(p1.init_wait_time == p2.init_wait_time);
        EXPECT_TRUE(p1.idle_session_wait_time == p2.idle_session_wait_time);
        EXPECT_TRUE(p1.read_only_mode == p2.read_only_mode);
        EXPECT_TRUE(p1.enable_scripting == p2.enable_scripting);
        EXPECT_TRUE(p1.controller_deployment == p2.controller_deployment);
        EXPECT_TRUE(p1.browser == p2.browser);
        EXPECT_TRUE(p1.no_user_config == p2.no_user_config);
        EXPECT_TRUE(p1.no_system_config == p2.no_system_config);
        if (!p1.command_line_settings.empty() || !p2.command_line_settings.empty()) {
            EXPECT_TRUE(p1.command_line_settings == p2.command_line_settings);
        }
        EXPECT_TRUE(p1.system_settings_json_exists == p2.system_settings_json_exists);
        EXPECT_TRUE(p1.user_settings_json_exists == p2.user_settings_json_exists);
        EXPECT_TRUE(p1.user_directory == p2.user_directory);
        if (!p1.warning_msgs.empty() || !p2.warning_msgs.empty()) {
            EXPECT_TRUE(p1.warning_msgs == p2.warning_msgs);
        }
        std::vector<std::string> debug_msgs;
        if (!p1.debug_msgs.empty() || !p2.debug_msgs.empty()) {
            EXPECT_TRUE(p1.debug_msgs == p2.debug_msgs);
        }
    }

private:
    fs::path working_directory;
};

TEST_F(ProgramSettingsTest, DefaultConstructor) {
    carta::ProgramSettings settings;
    EXPECT_FALSE(settings.help);
    EXPECT_FALSE(settings.version);
    EXPECT_FALSE(settings.no_http);
    EXPECT_FALSE(settings.no_log);
    EXPECT_FALSE(settings.no_browser);
    EXPECT_FALSE(settings.debug_no_auth);
    EXPECT_FALSE(settings.read_only_mode);
    EXPECT_FALSE(settings.enable_scripting);

    EXPECT_TRUE(settings.frontend_folder.empty());
    EXPECT_TRUE(settings.files.empty());

    EXPECT_EQ(settings.port.size(), 0);
    EXPECT_EQ(settings.omp_thread_count, -1);
    EXPECT_EQ(settings.zarr_file_io_concurrency, 0);
    EXPECT_EQ(settings.zarr_data_copy_concurrency, 0);
    EXPECT_EQ(settings.zarr_cache_pool_gib, 1.0);
    EXPECT_EQ(settings.fits_io_thread_count, 0);
    EXPECT_EQ(settings.top_level_folder, "/");
    EXPECT_EQ(settings.starting_folder, ".");
    EXPECT_EQ(settings.host, "0.0.0.0");
    EXPECT_EQ(settings.verbosity, 4);
    EXPECT_EQ(settings.wait_time, -1);
    EXPECT_EQ(settings.init_wait_time, -1);
    EXPECT_EQ(settings.idle_session_wait_time, -1);
}

TEST_F(ProgramSettingsTest, EmptyArugments) {
    auto settings = SettingsFromVector({"carta_backend"});
    CheckConsistency(settings, default_settings);
    settings = SettingsFromVector({"carta_backend", ""});
    CheckConsistency(settings, default_settings);
    ASSERT_THROW(settings = SettingsFromVector({"carta_backend", "--top_level_folder"}), cxxopts::OptionException);
}

TEST_F(ProgramSettingsTest, ExpectedValuesLong) {
    auto settings = SettingsFromString(
        "carta_backend --verbosity 6 --no_log --no_http --no_browser --host helloworld --port 1234 --omp_threads 10"
        " --zarr_io 3 --zarr_decode 7 --zarr_cache 2.5 --fits_io 5"
        " --top_level_folder /tmp --frontend_folder /var --exit_timeout 10 --initial_timeout 11 --debug_no_auth --read_only_mode "
        "--enable_scripting");
    EXPECT_EQ(settings.verbosity, 6);
    EXPECT_EQ(settings.no_log, true);
    EXPECT_EQ(settings.no_http, true);
    EXPECT_EQ(settings.no_browser, true);
    EXPECT_EQ(settings.host, "helloworld");
    EXPECT_EQ(settings.port[0], 1234);
    EXPECT_EQ(settings.omp_thread_count, 10);
    EXPECT_EQ(settings.zarr_file_io_concurrency, 3);
    EXPECT_EQ(settings.zarr_data_copy_concurrency, 7);
    EXPECT_EQ(settings.zarr_cache_pool_gib, 2.5);
    EXPECT_EQ(settings.fits_io_thread_count, 5);
    EXPECT_EQ(settings.top_level_folder, "/tmp");
    EXPECT_EQ(settings.frontend_folder, "/var");
    EXPECT_EQ(settings.wait_time, 10);
    EXPECT_EQ(settings.init_wait_time, 11);
    EXPECT_EQ(settings.debug_no_auth, true);
    EXPECT_EQ(settings.read_only_mode, true);
    EXPECT_EQ(settings.enable_scripting, true);
}

TEST_F(ProgramSettingsTest, ExpectedValuesShort) {
    auto settings = SettingsFromString("carta_backend -p 1234 -t 10");
    EXPECT_EQ(settings.port[0], 1234);
    EXPECT_EQ(settings.omp_thread_count, 10);
}

TEST_F(ProgramSettingsTest, OverrideDeprecatedRoot) {
    auto settings = SettingsFromVector({"carta_backend", "--root", "/tmp2", "--top_level_folder", "/tmp"});
    EXPECT_EQ(settings.top_level_folder, "/tmp");
    settings = SettingsFromVector({"carta_backend", "--top_level_folder", "/tmp", "--root", "/tmp2"});
    EXPECT_EQ(settings.top_level_folder, "/tmp");
}

TEST_F(ProgramSettingsTest, OverrideDeprecatedBase) {
    auto settings = SettingsFromVector({"carta_backend", "--base", "/tmp2", "/tmp"});
    EXPECT_EQ(settings.starting_folder, "/tmp");
    settings = SettingsFromVector({"carta_backend", "--base", "/tmp2", ImagesPath()});
    EXPECT_EQ(settings.starting_folder, ImagesPath());
}

TEST_F(ProgramSettingsTest, StartingFolderFromPositional) {
    auto file_path = ImagesPath();
    auto settings = SettingsFromVector({"carta_backend", file_path});
    EXPECT_EQ(settings.starting_folder, file_path);
    EXPECT_TRUE(settings.files.empty());
}

TEST_F(ProgramSettingsTest, IgnoreInvalidFolder) {
    auto image_dir = TestRoot() / "data" / "images_invalid";
    auto settings = SettingsFromVector({"carta_backend", image_dir});
    EXPECT_EQ(settings.starting_folder, default_settings.starting_folder);
    EXPECT_TRUE(settings.files.empty());
}

TEST_F(ProgramSettingsTest, IgnoreInvalidFile) {
    auto fits_image_path = FitsImages() / "invalid.fits";
    auto settings = SettingsFromVector({"carta_backend", fits_image_path});
    EXPECT_EQ(settings.starting_folder, default_settings.starting_folder);
    EXPECT_TRUE(settings.files.empty());
}

TEST_F(ProgramSettingsTest, FileImageFromPositional) {
    auto fits_image_path = FitsImages() / "noise_10px_10px.fits";
    auto settings = SettingsFromVector({"carta_backend", fits_image_path});
    EXPECT_EQ(settings.starting_folder, default_settings.starting_folder);
    ASSERT_EQ(settings.files.size(), 1);
    EXPECT_EQ(settings.files[0], fs::relative(fits_image_path, "/"));
}

TEST_F(ProgramSettingsTest, RelativeFileImageFromPositional) {
    auto absolute_image_path = FitsImages() / "noise_10px_10px.fits";
    fs::current_path(TestRoot());
    std::string relative_image_path = fs::relative(absolute_image_path);
    auto settings = SettingsFromVector({"carta_backend", relative_image_path});
    ASSERT_EQ(settings.files.size(), 1);
    EXPECT_EQ(settings.files[0], fs::relative(absolute_image_path, "/"));
}

TEST_F(ProgramSettingsTest, TrimExtraFolders) {
    auto absolute_image_path = FitsImages() / "noise_10px_10px.fits";
    fs::current_path(TestRoot());
    std::string relative_image_path = "./data/images/fits/noise_10px_10px.fits";
    auto settings = SettingsFromVector({"carta_backend", relative_image_path});
    ASSERT_EQ(settings.files.size(), 1);
    EXPECT_EQ(settings.files[0], fs::relative(absolute_image_path, "/"));
}

TEST_F(ProgramSettingsTest, FileImageRelativeToTopLevel) {
    auto top_level_path = ImagesPath();
    fs::current_path(TestRoot());

    std::string relative_image_path = "data/images/fits/noise_10px_10px.fits";
    auto settings = SettingsFromVector({"carta_backend", "--top_level_folder", top_level_path, relative_image_path});
    ASSERT_EQ(settings.files.size(), 1);
    EXPECT_EQ(settings.files[0], "fits/noise_10px_10px.fits");

    relative_image_path = "./data/images/fits/noise_10px_10px.fits";
    settings = SettingsFromVector({"carta_backend", "--top_level_folder", top_level_path, relative_image_path});
    ASSERT_EQ(settings.files.size(), 1);
    EXPECT_EQ(settings.files[0], "fits/noise_10px_10px.fits");

    relative_image_path = "../test/data/images/fits/noise_10px_10px.fits";
    settings = SettingsFromVector({"carta_backend", "--top_level_folder", top_level_path, relative_image_path});
    ASSERT_EQ(settings.files.size(), 1);
    EXPECT_EQ(settings.files[0], "fits/noise_10px_10px.fits");
}

TEST_F(ProgramSettingsTest, CasaImageSetFromPositional) {
    auto casa_image_path = CasaImages() / "noise_10px_10px.im";
    auto settings = SettingsFromVector({"carta_backend", casa_image_path});
    EXPECT_EQ(settings.files.size(), 1);
    EXPECT_EQ(settings.files[0], fs::relative(casa_image_path, "/"));
}

TEST_F(ProgramSettingsTest, MultipleImagesFromPositional) {
    auto casa_image_path = CasaImages() / "noise_10px_10px.im";
    auto fits_image_path = FitsImages() / "noise_10px_10px.fits";
    auto hdf5_image_path = Hdf5Images() / "noise_10px_10px.hdf5";

    auto settings = SettingsFromVector({"carta_backend", fits_image_path, casa_image_path, hdf5_image_path});
    ASSERT_EQ(settings.files.size(), 3);
    EXPECT_EQ(settings.files[0], fs::relative(fits_image_path, "/"));
    EXPECT_EQ(settings.files[1], fs::relative(casa_image_path, "/"));
    EXPECT_EQ(settings.files[2], fs::relative(hdf5_image_path, "/"));

    settings = SettingsFromVector({"carta_backend", casa_image_path, fits_image_path, hdf5_image_path});
    ASSERT_EQ(settings.files.size(), 3);
    EXPECT_EQ(settings.files[0], fs::relative(casa_image_path, "/"));
    EXPECT_EQ(settings.files[1], fs::relative(fits_image_path, "/"));
    EXPECT_EQ(settings.files[2], fs::relative(hdf5_image_path, "/"));
}

TEST_F(ProgramSettingsTest, ExpectedValuesLongJSON) {
    auto json_string = R"(
    {
        "verbosity": 6,
        "no_log": true,
        "no_http": true,
        "no_browser": true,
        "host": "helloworld",
        "port": [1234],
        "omp_threads": 10,
        "zarr_io": 3,
        "zarr_decode": 7,
        "zarr_cache": 0.5,
        "fits_io": 5,
        "top_level_folder": "/tmp",
        "frontend_folder": "/var",
        "exit_timeout": 10,
        "initial_timeout": 11,
        "read_only_mode": true,
        "enable_scripting": true
    })";
    nlohmann::json j = nlohmann::json::parse(json_string);

    carta::ProgramSettings settings;
    settings.SetSettingsFromJSON(j);

    EXPECT_EQ(settings.verbosity, 6);
    EXPECT_EQ(settings.no_log, true);
    EXPECT_EQ(settings.no_http, true);
    EXPECT_EQ(settings.no_browser, true);
    EXPECT_EQ(settings.host, "helloworld");
    EXPECT_EQ(settings.port[0], 1234);
    EXPECT_EQ(settings.omp_thread_count, 10);
    EXPECT_EQ(settings.zarr_file_io_concurrency, 3);
    EXPECT_EQ(settings.zarr_data_copy_concurrency, 7);
    EXPECT_EQ(settings.zarr_cache_pool_gib, 0.5);
    EXPECT_EQ(settings.fits_io_thread_count, 5);
    EXPECT_EQ(settings.top_level_folder, "/tmp");
    EXPECT_EQ(settings.frontend_folder, "/var");
    EXPECT_EQ(settings.wait_time, 10);
    EXPECT_EQ(settings.init_wait_time, 11);
    EXPECT_EQ(settings.read_only_mode, true);
    EXPECT_EQ(settings.enable_scripting, true);
}

TEST_F(ProgramSettingsTest, ValidateJSONFromFileWithGoodFields) {
    auto input = SettingsPath() / "settings-good-fields.json";
    carta::ProgramSettings settings;
    auto j = settings.JSONSettingsFromFile(input);
    EXPECT_EQ(j.size(), 13);
    EXPECT_EQ(j["verbosity"], 5);
    EXPECT_EQ(j["port"][0], 1234);
    EXPECT_EQ(j["omp_threads"], 10);
    EXPECT_EQ(j["exit_timeout"], 10);
    EXPECT_EQ(j["initial_timeout"], 11);
    EXPECT_EQ(j["no_log"], true);
    EXPECT_EQ(j["no_http"], true);
    EXPECT_EQ(j["no_browser"], true);
    EXPECT_EQ(j["host"], "helloworld");
    EXPECT_EQ(j["top_level_folder"], "/tmp");
    EXPECT_EQ(j["frontend_folder"], "/var");
    EXPECT_EQ(j["read_only_mode"], true);
    EXPECT_EQ(j["enable_scripting"], true);
}

TEST_F(ProgramSettingsTest, ValidateJSONFromFileWithBadFields) {
    fs::current_path(TestRoot());
    const std::string input = SettingsPath() / "settings-bad-fields.json";
    carta::ProgramSettings settings;
    auto j = settings.JSONSettingsFromFile(input);
    settings.SetSettingsFromJSON(j);
    EXPECT_EQ(j.size(), 0);
}

// The zarr_cache value in a settings file is kept as it is written, for example 2.5 or -1.
// The settings do not change a negative value. The carta-zarr context treats it as zero later.
TEST_F(ProgramSettingsTest, AZarrCacheInAFileIsKeptAsGiven) {
    const auto read_cache = [](const std::string& value) {
        const auto path = fs::temp_directory_path() / fmt::format("carta-zarr-cache-{}.json", ::getpid());
        std::ofstream(path) << "{\"zarr_cache\": " << value << "}";
        carta::ProgramSettings settings;
        auto j = settings.JSONSettingsFromFile(path);
        settings.SetSettingsFromJSON(j);
        fs::remove(path);
        return settings.zarr_cache_pool_gib;
    };
    EXPECT_EQ(read_cache("2.5"), 2.5);
    EXPECT_EQ(read_cache("2"), 2.0);
    EXPECT_EQ(read_cache("0"), 0.0);
    EXPECT_EQ(read_cache("-1"), -1.0);
}

TEST_F(ProgramSettingsTest, AZarrCacheOnTheCommandLineIsKeptAsGiven) {
    auto settings = SettingsFromString("carta_backend --zarr_cache=-1");
    EXPECT_EQ(settings.zarr_cache_pool_gib, -1.0);
    EXPECT_EQ(settings.command_line_settings["zarr_cache"], -1.0);

    settings = SettingsFromString("carta_backend --zarr_cache=2.5");
    EXPECT_EQ(settings.zarr_cache_pool_gib, 2.5);
    EXPECT_EQ(settings.command_line_settings["zarr_cache"], 2.5);
}

// A zarr_cache value with a unit, such as 512MiB, is refused. It is not read as 512 GiB.
TEST_F(ProgramSettingsTest, AZarrCacheWithAUnitOnTheCommandLineIsRefused) {
    EXPECT_THROW(SettingsFromString("carta_backend --zarr_cache=512MiB"), cxxopts::OptionException);
    EXPECT_THROW(SettingsFromString("carta_backend --zarr_cache=inf"), cxxopts::OptionException);
    EXPECT_THROW(SettingsFromString("carta_backend --zarr_cache=abc"), cxxopts::OptionException);
    EXPECT_THROW(SettingsFromString("carta_backend --zarr_cache=0x10"), cxxopts::OptionException);
    EXPECT_THROW(SettingsFromVector({"carta_backend", "--zarr_cache", " 2"}), cxxopts::OptionException);
    EXPECT_THROW(SettingsFromString("carta_backend --zarr_cache=1e999"), cxxopts::OptionException);
    EXPECT_EQ(SettingsFromString("carta_backend --zarr_cache=.5").zarr_cache_pool_gib, 0.5);
    EXPECT_EQ(SettingsFromString("carta_backend --zarr_cache=2e-1").zarr_cache_pool_gib, 0.2);
}

// An integer setting outside the range of int is ignored. It is not wrapped, for example from 4294967297 to 1.
TEST_F(ProgramSettingsTest, AnIntegerOutOfRangeInAFileIsIgnored) {
    const auto path = fs::temp_directory_path() / fmt::format("carta-int-range-{}.json", ::getpid());
    std::ofstream(path) << R"({"zarr_decode": 4294967297, "zarr_io": -4294967297, "verbosity": 2})";
    carta::ProgramSettings settings;
    settings.SetSettingsFromJSON(settings.JSONSettingsFromFile(path));
    fs::remove(path);
    EXPECT_EQ(settings.zarr_data_copy_concurrency, 0);
    EXPECT_EQ(settings.zarr_file_io_concurrency, 0);
    EXPECT_EQ(settings.verbosity, 2);
    EXPECT_EQ(settings.warning_msgs.size(), 1);
}

// A user value out of range does not replace a valid system value. The files are merged as ApplyJSONSettings merges them.
TEST_F(ProgramSettingsTest, AUserIntegerOutOfRangeKeepsTheSystemValue) {
    const auto system_path = fs::temp_directory_path() / fmt::format("carta-int-system-{}.json", ::getpid());
    const auto user_path = fs::temp_directory_path() / fmt::format("carta-int-user-{}.json", ::getpid());
    std::ofstream(system_path) << R"({"zarr_decode": 2, "omp_threads": 3})";
    std::ofstream(user_path) << R"({"zarr_decode": 4294967297, "omp_threads": -4294967297})";
    carta::ProgramSettings settings;
    auto merged = settings.JSONSettingsFromFile(system_path);
    merged.merge_patch(settings.JSONSettingsFromFile(user_path));
    settings.SetSettingsFromJSON(merged);
    fs::remove(system_path);
    fs::remove(user_path);
    EXPECT_EQ(settings.zarr_data_copy_concurrency, 2);
    EXPECT_EQ(settings.omp_thread_count, 3);
    EXPECT_EQ(settings.warning_msgs.size(), 1);
}

// A port out of range is ignored, whether it is one number or in a list
TEST_F(ProgramSettingsTest, APortOutOfRangeInAFileIsIgnored) {
    const auto path = fs::temp_directory_path() / fmt::format("carta-port-range-{}.json", ::getpid());
    for (const auto* text : {R"({"port": 4294967297})", R"({"port": [3003, 4294967297]})"}) {
        std::ofstream(path) << text;
        carta::ProgramSettings settings;
        settings.SetSettingsFromJSON(settings.JSONSettingsFromFile(path));
        EXPECT_TRUE(settings.port.empty()) << text;
        EXPECT_EQ(settings.warning_msgs.size(), 1) << text;
    }
    fs::remove(path);
}

// The bounds of an integer setting are kept, and a value near 2^64 is not read as a negative number
TEST_F(ProgramSettingsTest, IntegerSettingsKeepTheirBounds) {
    const auto path = fs::temp_directory_path() / fmt::format("carta-int-bounds-{}.json", ::getpid());
    const std::vector<std::pair<std::string, int>> kept = {
        {R"({"zarr_io": 2147483647})", 2147483647}, {R"({"zarr_io": -2147483648})", -2147483648}};
    for (const auto& [text, value] : kept) {
        std::ofstream(path) << text;
        carta::ProgramSettings settings;
        settings.SetSettingsFromJSON(settings.JSONSettingsFromFile(path));
        EXPECT_EQ(settings.zarr_file_io_concurrency, value) << text;
        EXPECT_TRUE(settings.warning_msgs.empty()) << text;
    }
    for (const auto* text : {R"({"zarr_io": 2147483648})", R"({"zarr_io": -2147483649})", R"({"zarr_io": 18446744073709551615})"}) {
        std::ofstream(path) << text;
        carta::ProgramSettings settings;
        settings.SetSettingsFromJSON(settings.JSONSettingsFromFile(path));
        EXPECT_EQ(settings.zarr_file_io_concurrency, 0) << text;
        EXPECT_EQ(settings.warning_msgs.size(), 1) << text;
    }
    fs::remove(path);
}

// A port is from 0 to 65535. The end of a range of ports can also be -1.
TEST_F(ProgramSettingsTest, PortsKeepTheirBounds) {
    const auto path = fs::temp_directory_path() / fmt::format("carta-port-bounds-{}.json", ::getpid());
    const std::vector<std::pair<std::string, std::vector<int>>> kept = {
        {R"({"port": 65535})", {65535}}, {R"({"port": 0})", {0}}, {R"({"port": [3003, -1]})", {3003, -1}}};
    for (const auto& [text, ports] : kept) {
        std::ofstream(path) << text;
        carta::ProgramSettings settings;
        settings.SetSettingsFromJSON(settings.JSONSettingsFromFile(path));
        EXPECT_EQ(settings.port, ports) << text;
        EXPECT_TRUE(settings.warning_msgs.empty()) << text;
    }
    for (const auto* text :
        {R"({"port": 65536})", R"({"port": -1})", R"({"port": [3003, 65536]})", R"({"port": [18446744073709551615]})"}) {
        std::ofstream(path) << text;
        carta::ProgramSettings settings;
        settings.SetSettingsFromJSON(settings.JSONSettingsFromFile(path));
        EXPECT_TRUE(settings.port.empty()) << text;
        EXPECT_EQ(settings.warning_msgs.size(), 1) << text;
    }
    fs::remove(path);
}

// A Zarr setting of the wrong type in a settings file is refused, rather than converted
TEST_F(ProgramSettingsTest, ZarrSettingsOfTheWrongTypeAreRefused) {
    const auto path = fs::temp_directory_path() / fmt::format("carta-zarr-types-{}.json", ::getpid());
    std::ofstream(path) << R"({"zarr_io": 2.5, "zarr_decode": "4", "zarr_cache": "2.5"})";
    carta::ProgramSettings settings;
    auto j = settings.JSONSettingsFromFile(path);
    fs::remove(path);
    EXPECT_EQ(j.size(), 0) << j.dump();
}

// The schema gives each setting the type that the backend stores it as, for example "number" for a double.
// This way the schema does not refuse a value that the backend accepts.
TEST_F(ProgramSettingsTest, TheSchemaTypesMatchTheSettings) {
    const auto& properties = carta::Json::Schema("backend")["properties"];
    carta::ProgramSettings settings;
    const auto expect_type = [&](const std::string& key, const std::string& type) {
        if (properties.contains(key)) {
            EXPECT_EQ(properties[key].value("type", ""), type) << key;
        }
    };
    for (const auto& [key, elem] : settings.int_keys_map) {
        expect_type(key, "integer");
    }
    for (const auto& [key, elem] : settings.double_keys_map) {
        expect_type(key, "number");
    }
    for (const auto& [key, elem] : settings.bool_keys_map) {
        expect_type(key, "boolean");
    }
    for (const auto& [key, elem] : settings.strings_keys_map) {
        expect_type(key, "string");
    }
}

// The Zarr and FITS settings are in the schema, with the defaults the backend uses
TEST_F(ProgramSettingsTest, TheSchemaHasTheZarrAndFitsSettingsAndTheirDefaults) {
    const auto& properties = carta::Json::Schema("backend")["properties"];
    carta::ProgramSettings settings;
    ASSERT_TRUE(properties.contains("zarr_io"));
    ASSERT_TRUE(properties.contains("zarr_decode"));
    ASSERT_TRUE(properties.contains("zarr_cache"));
    EXPECT_EQ(properties["zarr_io"]["default"].get<int>(), settings.zarr_file_io_concurrency);
    EXPECT_EQ(properties["zarr_decode"]["default"].get<int>(), settings.zarr_data_copy_concurrency);
    EXPECT_EQ(properties["zarr_cache"]["default"].get<double>(), settings.zarr_cache_pool_gib);
    ASSERT_TRUE(properties.contains("fits_io"));
    EXPECT_EQ(properties["fits_io"]["default"].get<int>(), settings.fits_io_thread_count);
}

TEST_F(ProgramSettingsTest, TestValuesFromGoodSettings) {
    auto input = SettingsPath() / "settings-good-fields.json";
    carta::ProgramSettings settings;
    auto j = settings.JSONSettingsFromFile(input);
    settings.SetSettingsFromJSON(j);
    EXPECT_EQ(settings.verbosity, 5);
    EXPECT_EQ(settings.no_log, true);
    EXPECT_EQ(settings.no_http, true);
    EXPECT_EQ(settings.no_browser, true);
    EXPECT_EQ(settings.host, "helloworld");
    EXPECT_EQ(settings.port[0], 1234);
    EXPECT_EQ(settings.omp_thread_count, 10);
    EXPECT_EQ(settings.top_level_folder, "/tmp");
    EXPECT_EQ(settings.frontend_folder, "/var");
    EXPECT_EQ(settings.wait_time, 10);
    EXPECT_EQ(settings.init_wait_time, 11);
    EXPECT_EQ(settings.read_only_mode, true);
    EXPECT_EQ(settings.enable_scripting, true);
}

TEST_F(ProgramSettingsTest, TestDefaultsFallbackFromBadSettings) {
    auto input = SettingsPath() / "settings-bad-fields.json";
    carta::ProgramSettings settings;
    auto j = settings.JSONSettingsFromFile(input);
    settings.SetSettingsFromJSON(j);
    EXPECT_EQ(settings.verbosity, 4);
    EXPECT_EQ(settings.no_log, false);
    EXPECT_EQ(settings.no_http, false);
    EXPECT_EQ(settings.no_browser, false);
    EXPECT_EQ(settings.host, "0.0.0.0");
    EXPECT_EQ(settings.port.size(), 0);
    EXPECT_EQ(settings.omp_thread_count, -1);
    EXPECT_EQ(settings.top_level_folder, "/");
    EXPECT_EQ(settings.frontend_folder, "");
    EXPECT_EQ(settings.wait_time, -1);
    EXPECT_EQ(settings.init_wait_time, -1);
    EXPECT_EQ(settings.read_only_mode, false);
    EXPECT_EQ(settings.enable_scripting, false);
}

TEST_F(ProgramSettingsTest, TestFileQueryStringEmptyFiles) {
    std::vector<std::string> files;
    auto url_string = carta::HttpServer::GetFileUrlString(files);
    EXPECT_EQ(url_string, "");
}

TEST_F(ProgramSettingsTest, TestFileQueryStringSingleFile) {
    auto file_path = FitsImages() / "noise_3d.fits";
    std::vector<std::string> files;
    files.push_back(file_path);
    auto url_string = carta::HttpServer::GetFileUrlString(files);
    EXPECT_EQ(url_string, fmt::format("file={}", SafeStringEscape(file_path)));
}

TEST_F(ProgramSettingsTest, TestFileQueryStringTwoFilesSameFolder) {
    std::vector<std::string> files;
    files.push_back(FitsImages() / "noise_3d.fits");
    files.push_back(FitsImages() / "noise_4d.fits");
    auto folder = SafeStringEscape(FitsImages());

    auto url_string = carta::HttpServer::GetFileUrlString(files);
    EXPECT_EQ(url_string, fmt::format("folder={}&files={}", folder, "noise_3d.fits,noise_4d.fits"));
}

TEST_F(ProgramSettingsTest, TestFileQueryStringTwoFilesDifferentFolder) {
    std::vector<std::string> files;
    files.push_back(FitsImages() / "noise_3d.fits");
    files.push_back(Hdf5Images() / "noise_10px_10px.hdf5");
    auto fits_file = SafeStringEscape(fs::absolute(FitsImages() / "noise_3d.fits"));
    auto hdf5_file = SafeStringEscape(fs::absolute(Hdf5Images() / "noise_10px_10px.hdf5"));

    auto url_string = carta::HttpServer::GetFileUrlString(files);
    EXPECT_EQ(url_string, fmt::format("files={},{}", fits_file, hdf5_file));
}
