/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <chrono>
#include <fstream>
#include <thread>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "HttpServer/HttpServer.h"
#include "Logger/Logger.h"
#include "Main/ProgramSettings.h"

#include "CommonTestUtilities.h"

using json = nlohmann::json;
using namespace std::string_literals;

// Allows testing of protected methods in HttpServer without polluting the original class
class TestHttpServer : public carta::HttpServer {
public:
    TestHttpServer(std::shared_ptr<SessionManager> session_manager, fs::path root_folder, std::string auth_token, bool read_only_mode,
        bool enable_database = true, std::string url_prefix = "", fs::path system_directory = UserDirectory() / "system_config")
        : carta::HttpServer(session_manager, root_folder, UserDirectory(), auth_token, read_only_mode, true, enable_database, false, true,
              url_prefix, system_directory) {}
    FRIEND_TEST(RestApiTest, RuntimeConfigWithDatabase);
    FRIEND_TEST(RestApiTest, RuntimeConfigReadOnly);
    FRIEND_TEST(RestApiTest, RuntimeConfigWithoutDatabase);
    FRIEND_TEST(RestApiTest, RuntimeConfigWithUrlPrefix);

    FRIEND_TEST(RestApiTest, MissingStartingPrefs);
    FRIEND_TEST(RestApiTest, EmptyStartingPrefs);
    FRIEND_TEST(RestApiTest, MalformedStartingPrefs);
    FRIEND_TEST(RestApiTest, GetExistingPrefs);
    FRIEND_TEST(RestApiTest, UpdatePrefsEmpty);
    FRIEND_TEST(RestApiTest, UpdatePrefsNotJson);
    FRIEND_TEST(RestApiTest, UpdatePrefsInvalidResult);
    FRIEND_TEST(RestApiTest, UpdatePrefsSingleKey);
    FRIEND_TEST(RestApiTest, UpdatePrefsKeyList);
    FRIEND_TEST(RestApiTest, UpdatePrefsExistingMalformed);
    FRIEND_TEST(RestApiTest, UpdatePrefsExistingMalformedNoChange);
    FRIEND_TEST(RestApiTest, DeletePrefsEmpty);
    FRIEND_TEST(RestApiTest, DeletePrefsNotJson);
    FRIEND_TEST(RestApiTest, DeletePrefsIgnoresInvalidKeys);
    FRIEND_TEST(RestApiTest, DeletePrefsHandlesMissingKeys);
    FRIEND_TEST(RestApiTest, DeletePrefsSingleKey);
    FRIEND_TEST(RestApiTest, DeletePrefsKeyList);
    FRIEND_TEST(RestApiTest, SetPrefsReadOnly);

    FRIEND_TEST(RestApiTest, EmptyStartingLayouts);
    FRIEND_TEST(RestApiTest, GetExistingLayouts);
    FRIEND_TEST(RestApiTest, DeleteLayout);
    FRIEND_TEST(RestApiTest, DeleteLayoutEmpty);
    FRIEND_TEST(RestApiTest, DeleteLayoutNotJson);
    FRIEND_TEST(RestApiTest, DeleteLayoutIgnoresInvalidKeys);
    FRIEND_TEST(RestApiTest, DeleteLayoutMissingName);
    FRIEND_TEST(RestApiTest, SetLayout);
    FRIEND_TEST(RestApiTest, SetLayoutNotJson);
    FRIEND_TEST(RestApiTest, SetLayoutInvalidResult);
    FRIEND_TEST(RestApiTest, SetLayoutReadOnly);

    FRIEND_TEST(RestApiTest, EmptyStartingSnippets);
    FRIEND_TEST(RestApiTest, GetExistingSnippets);
    FRIEND_TEST(RestApiTest, GetGlobalSnippets);
    FRIEND_TEST(RestApiTest, GlobalSnippetsMergeWithUserSnippets);
    FRIEND_TEST(RestApiTest, UserSnippetsOverrideGlobalSnippets);
    FRIEND_TEST(RestApiTest, GlobalSnippetsOnlyApplyToSnippets);
    FRIEND_TEST(RestApiTest, GlobalSnippetThatIsNotAnObjectIsSkipped);
    FRIEND_TEST(RestApiTest, UnreadableGlobalSnippetFolderIsSkipped);
    FRIEND_TEST(RestApiTest, GlobalSnippetWithInvalidNameIsSkipped);
    FRIEND_TEST(RestApiTest, UnreadableSnippetFileIsSkipped);
    FRIEND_TEST(RestApiTest, UnreadableUserFolderIsAnError);
    FRIEND_TEST(RestApiTest, NoGlobalSnippetsWithoutSystemDirectory);
    FRIEND_TEST(RestApiTest, InvalidUserSnippetDoesNotHideGlobalSnippet);
    FRIEND_TEST(RestApiTest, PreviousSnippetIsOnlyReadFromUserFolder);
    FRIEND_TEST(RestApiTest, DeleteGlobalSnippetKeepsUserFile);
    FRIEND_TEST(RestApiTest, DeleteUserSnippetMarkedSiteScoped);
    FRIEND_TEST(RestApiTest, DeleteSnippet);
    FRIEND_TEST(RestApiTest, DeleteSnippetEmpty);
    FRIEND_TEST(RestApiTest, DeleteSnippetNotJson);
    FRIEND_TEST(RestApiTest, DeleteSnippetIgnoresInvalidKeys);
    FRIEND_TEST(RestApiTest, DeleteSnippetMissingName);
    FRIEND_TEST(RestApiTest, SetSnippet);
    FRIEND_TEST(RestApiTest, SetSnippetNotJson);
    FRIEND_TEST(RestApiTest, SetSnippetInvalidResult);
    FRIEND_TEST(RestApiTest, SetSnippetReadOnly);

    FRIEND_TEST(RestApiTest, EmptyStartingWorkspaces);
    FRIEND_TEST(RestApiTest, GetExistingWorkspaceList);
    FRIEND_TEST(RestApiTest, GetExistingWorkspace);
    FRIEND_TEST(RestApiTest, GetMissingWorkspace);
    FRIEND_TEST(RestApiTest, DeleteWorkspace);
    FRIEND_TEST(RestApiTest, DeleteWorkspaceEmpty);
    FRIEND_TEST(RestApiTest, DeleteWorkspaceNotJson);
    FRIEND_TEST(RestApiTest, DeleteWorkspaceIgnoresInvalidKeys);
    FRIEND_TEST(RestApiTest, DeleteWorkspaceMissingName);
    FRIEND_TEST(RestApiTest, SetWorkspace);
    FRIEND_TEST(RestApiTest, SetWorkspaceNotJson);
    FRIEND_TEST(RestApiTest, SetWorkspaceInvalidResult);
    FRIEND_TEST(RestApiTest, SetWorkspaceReadOnly);

    FRIEND_TEST(RestApiTest, SetSnippetNameIsNotAPath);
    FRIEND_TEST(RestApiTest, GetWorkspaceNameIsNotAPath);
    FRIEND_TEST(RestApiTest, DeleteSnippetNameIsNotAPath);

    FRIEND_TEST(RestApiTest, SendScriptingRequest);
    FRIEND_TEST(RestApiTest, SendScriptingRequestSessionNotFound);
    FRIEND_TEST(RestApiTest, SendScriptingRequestBadJson);
    FRIEND_TEST(RestApiTest, SendScriptingRequestServerError);
    FRIEND_TEST(RestApiTest, OnScriptingResponse);
    FRIEND_TEST(RestApiTest, OnScriptingResponseFailure);
    FRIEND_TEST(RestApiTest, OnScriptingResponseBadResponse);
};

class RestApiTest : public ::testing::Test {
public:
    std::unique_ptr<TestHttpServer> _frontend_server;
    std::unique_ptr<TestHttpServer> _frontend_server_read_only_mode;
    fs::path test_user_folder;
    fs::path preferences_path;
    fs::path layouts_path;
    fs::path snippets_path;
    fs::path global_snippets_path;
    fs::path workspaces_path;
    json example_options;
    json new_options;
    json example_layout;
    json example_snippet;
    json example_workspace;

    RestApiTest() {
        test_user_folder = fs::path(getenv("HOME")) / CARTA_USER_FOLDER_PREFIX;
        preferences_path = test_user_folder / "config/preferences.json";
        layouts_path = test_user_folder / "config/layouts";
        snippets_path = test_user_folder / "config/snippets";
        global_snippets_path = test_user_folder / "system_config/snippets";
        workspaces_path = test_user_folder / "config/workspaces";

        example_options = R"({
            "$schema": "https://cartavis.org/schemas/preferences_schema_2.json",
            "version": 2,
            "astGridVisible": false,
            "beamColor": "#8A9BA8",
            "beamType": "open",
            "beamVisible": true,
            "beamWidth": 1
        })"_json;

        new_options = R"({
            "$schema": "https://cartavis.org/schemas/preferences_schema_2.json",
            "version": 2
        })"_json;

        example_layout = R"({
            "$schema": "https://cartavis.org/schemas/layout_schema_2.json",
            "layoutVersion": 2,
            "docked": {
                "type": "stack",
                "content": [
                    {
                        "type": "component",
                        "id": "image-view",
                        "height": 70
                    }
                ]
            },
            "floating": []
        })"_json;

        example_snippet = R"({
            "$schema": "https://cartavis.org/schemas/snippet_schema_1.json",
            "snippetVersion": 1,
            "frontendVersion": "v3.0.0-beta.0",
            "tags": ["example"],
            "categories": ["example/test", "test/example"],
            "requires": [],
            "code": "console.log(\"Hello world!\");"
        })"_json;

        example_workspace = R"({
            "$schema": "https://cartavis.org/schemas/workspace_schema_2.json",
            "workspaceVersion": 2,
            "frontendVersion": "v3.0.0-beta.0",
            "description": "Example workspace",
            "files": [{
                "id": 0,
                "source": {
                    "type": "file",
                    "directory": "test",
                    "filename": "A.fits",
                    "hdu": "0"
                },
                "renderConfig": {
                  "colorMap": "magma"
                }
            }, {
                "id": 1,
                "source": {
                    "type": "file",
                    "directory": "test",
                    "filename": "B.fits"
                },
                "references": {
                    "spatial": 0,
                    "spectral": 0
                }
            }],
            "references": {
                "spatial": 0,
                "spectral": 0
            }
        })"_json;
    }
    void SetUp() {
        _frontend_server.reset(new TestHttpServer(nullptr, "/", "my_test_key", false));
        _frontend_server_read_only_mode.reset(new TestHttpServer(nullptr, "/", "my_test_key", true));

        // Guard to avoid deleting a real user directory
        ASSERT_NE(CARTA_USER_FOLDER_PREFIX, ".carta");
        ASSERT_NE(CARTA_USER_FOLDER_PREFIX, ".carta-beta");
        // Remove .carta-unit-tests
        fs::remove_all(test_user_folder);
    }

    void WriteDefaultPrefs() {
        fs::create_directories(preferences_path.parent_path());
        std::ofstream(preferences_path.string()) << example_options.dump(4);
    }

    void WriteEmptyPrefs() {
        fs::create_directories(preferences_path.parent_path());
        std::ofstream(preferences_path.string()) << "";
    }

    void WriteMalformedPrefs() {
        fs::create_directories(preferences_path.parent_path());
        std::ofstream(preferences_path.string()) << "this is not a json file!";
    }

    void WriteDefaultLayouts() {
        fs::create_directories(layouts_path);
        std::ofstream((layouts_path / "test_layout.json").string()) << example_layout.dump(4);
        std::ofstream((layouts_path / "test_layout2.json").string()) << example_layout.dump();
        std::ofstream((layouts_path / "test_layout3.json").string()) << "this is not a json file!";
        std::ofstream((layouts_path / "bad_layout_name").string()) << example_layout.dump(4);
    }

    void WriteDefaultSnippets() {
        fs::create_directories(snippets_path);
        std::ofstream((snippets_path / "test_snippet.json").string()) << example_snippet.dump(4);
        std::ofstream((snippets_path / "test_snippet2.json").string()) << example_snippet.dump();
        std::ofstream((snippets_path / "test_snippet3.json").string()) << "this is not a json file!";
        std::ofstream((snippets_path / "bad_snippet_name").string()) << example_snippet.dump(4);
    }

    void WriteDefaultGlobalSnippets() {
        fs::create_directories(global_snippets_path);
        std::ofstream((global_snippets_path / "global_snippet.json").string()) << example_snippet.dump(4);
    }

    void WriteDefaultWorkspaces() {
        fs::create_directories(workspaces_path);
        std::ofstream((workspaces_path / "test_workspace.json").string()) << example_workspace.dump(4);
        std::ofstream((workspaces_path / "test_workspace2.json").string()) << example_workspace.dump();
        std::ofstream((workspaces_path / "test_workspace3.json").string()) << "this is not a json file!";
        std::ofstream((workspaces_path / "bad_workspace_name").string()) << example_workspace.dump(4);
    }

    void TearDown() {
        // Guard to avoid deleting a real user directory
        ASSERT_NE(CARTA_USER_FOLDER_PREFIX, ".carta");
        ASSERT_NE(CARTA_USER_FOLDER_PREFIX, ".carta-beta");
        // Remove .carta-unit-tests
        fs::remove_all(test_user_folder);
    }

private:
    fs::path working_directory;
};

TEST_F(RestApiTest, RuntimeConfigWithDatabase) {
    auto runtime_config = _frontend_server->GetRuntimeConfig();
    EXPECT_EQ(runtime_config, json({{"apiAddress", "/api"}, {"database", "readWrite"}}));
}

TEST_F(RestApiTest, RuntimeConfigReadOnly) {
    auto runtime_config = _frontend_server_read_only_mode->GetRuntimeConfig();
    EXPECT_EQ(runtime_config, json({{"apiAddress", "/api"}, {"database", "readOnly"}}));
}

TEST_F(RestApiTest, RuntimeConfigWithoutDatabase) {
    // Without a database, read-only mode does not matter
    for (bool read_only_mode : {false, true}) {
        TestHttpServer server(nullptr, "/", "my_test_key", read_only_mode, false);
        auto runtime_config = server.GetRuntimeConfig();
        EXPECT_EQ(runtime_config, json({{"apiAddress", "/api"}, {"database", "none"}}));
    }
}

TEST_F(RestApiTest, RuntimeConfigWithUrlPrefix) {
    TestHttpServer server(nullptr, "/", "my_test_key", true, true, "/carta");
    auto runtime_config = server.GetRuntimeConfig();
    EXPECT_EQ(runtime_config, json({{"apiAddress", "/carta/api"}, {"database", "readOnly"}}));
}

TEST_F(RestApiTest, MissingStartingPrefs) {
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_EQ(existing_preferences, json({{"version", 2}}));
}

TEST_F(RestApiTest, EmptyStartingPrefs) {
    WriteEmptyPrefs();
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_EQ(existing_preferences, json({{"version", 2}}));
}

TEST_F(RestApiTest, MalformedStartingPrefs) {
    WriteMalformedPrefs();
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_EQ(existing_preferences, json());
}

TEST_F(RestApiTest, GetExistingPrefs) {
    WriteDefaultPrefs();
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_EQ(existing_preferences, example_options);
}

TEST_F(RestApiTest, UpdatePrefsEmpty) {
    WriteDefaultPrefs();
    auto status = _frontend_server->UpdatePreferencesFromString("");
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, UpdatePrefsNotJson) {
    WriteDefaultPrefs();
    auto status = _frontend_server->UpdatePreferencesFromString("this_is_not_a_json_string");
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, UpdatePrefsInvalidResult) {
    WriteDefaultPrefs();
    json prefs = {{"beamColor", 3}};
    auto status = _frontend_server->UpdatePreferencesFromString(prefs.dump());
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, UpdatePrefsSingleKey) {
    WriteDefaultPrefs();
    json prefs = {{"beamType", "solid"}};
    auto status = _frontend_server->UpdatePreferencesFromString(prefs.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_TRUE(existing_preferences["beamType"] == "solid");
    // Check that only the beamType key has been modified
    existing_preferences["beamType"] = "open";
    EXPECT_EQ(existing_preferences, example_options);
    // Check that the original prefs were not backed up
    EXPECT_FALSE(fs::exists(preferences_path.string() + ".bak"));
}

TEST_F(RestApiTest, UpdatePrefsKeyList) {
    WriteDefaultPrefs();
    json prefs = {{"beamType", "solid"}, {"beamColor", "#FFFFFF"}};
    auto status = _frontend_server->UpdatePreferencesFromString(prefs.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_TRUE(existing_preferences["beamType"] == "solid");
    EXPECT_TRUE(existing_preferences["beamColor"] == "#FFFFFF");
    // Check that only the beamType and beamColor keys have been modified
    existing_preferences["beamType"] = "open";
    existing_preferences["beamColor"] = "#8A9BA8";
    EXPECT_EQ(existing_preferences, example_options);
    // Check that the original prefs were not backed up
    EXPECT_FALSE(fs::exists(preferences_path.string() + ".bak"));
}

TEST_F(RestApiTest, UpdatePrefsExistingMalformed) {
    WriteMalformedPrefs();
    json prefs = {{"beamType", "solid"}};
    auto status = _frontend_server->UpdatePreferencesFromString(prefs.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_TRUE(existing_preferences["beamType"] == "solid");
    // Check that the other preferences were reset
    existing_preferences.erase("beamType");
    EXPECT_EQ(existing_preferences, new_options);
    // Check that the original prefs were backed up
    EXPECT_TRUE(fs::exists(preferences_path.string() + ".bak"));
}

TEST_F(RestApiTest, UpdatePrefsExistingMalformedNoChange) {
    WriteMalformedPrefs();
    json prefs = {{"version", "2"}};
    auto status = _frontend_server->UpdatePreferencesFromString(prefs.dump());
    EXPECT_EQ(status, HTTP_200);
    // Check that the preferences are blank (still malformed)
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_EQ(existing_preferences, json());
    // Check that the original prefs were not backed up
    EXPECT_FALSE(fs::exists(preferences_path.string() + ".bak"));
}

TEST_F(RestApiTest, DeletePrefsEmpty) {
    WriteDefaultPrefs();
    auto status = _frontend_server->ClearPreferencesFromString("");
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, DeletePrefsNotJson) {
    WriteDefaultPrefs();
    auto status = _frontend_server->ClearPreferencesFromString("this_is_not_a_json_string");
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, DeletePrefsIgnoresInvalidKeys) {
    WriteDefaultPrefs();
    json keys = {{"keys", {24}}};
    auto status = _frontend_server->ClearPreferencesFromString(keys.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_EQ(existing_preferences, example_options);
}

TEST_F(RestApiTest, DeletePrefsHandlesMissingKeys) {
    WriteDefaultPrefs();
    json keys = {{"keys", {"thisKeyIsDefinitelyMissing"}}};
    auto status = _frontend_server->ClearPreferencesFromString(keys.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_EQ(existing_preferences, example_options);
}

TEST_F(RestApiTest, DeletePrefsSingleKey) {
    WriteDefaultPrefs();
    json keys = {{"keys", {"beamType"}}};
    auto status = _frontend_server->ClearPreferencesFromString(keys.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_TRUE(existing_preferences["beamType"].empty());
    // Check that only the beamType key has been modified
    existing_preferences["beamType"] = "open";
    EXPECT_EQ(existing_preferences, example_options);
}

TEST_F(RestApiTest, DeletePrefsKeyList) {
    WriteDefaultPrefs();
    json keys = {{"keys", {"beamType", "beamColor"}}};
    auto status = _frontend_server->ClearPreferencesFromString(keys.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_preferences = _frontend_server->GetExistingPreferences();
    EXPECT_TRUE(existing_preferences["beamType"].empty());
    EXPECT_TRUE(existing_preferences["beamColor"].empty());
    // Check that only the beamType and beamColor keys have been modified
    existing_preferences["beamType"] = "open";
    existing_preferences["beamColor"] = "#8A9BA8";
    EXPECT_EQ(existing_preferences, example_options);
}

TEST_F(RestApiTest, SetPrefsReadOnly) {
    json keys = {{"keys"}, example_options};
    auto status = _frontend_server_read_only_mode->UpdatePreferencesFromString(keys.dump());
    EXPECT_EQ(status, HTTP_400);

    WriteDefaultPrefs();
    keys = {{"keys", {"beamType"}}};
    status = _frontend_server_read_only_mode->ClearPreferencesFromString(keys.dump());
    EXPECT_EQ(status, HTTP_400);

    keys = {{"keys", {"beamType", "beamColor"}}};
    status = _frontend_server_read_only_mode->ClearPreferencesFromString(keys.dump());
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, EmptyStartingLayouts) {
    auto existing_layouts = _frontend_server->GetExistingObjects("layout");
    EXPECT_TRUE(existing_layouts.empty());
}

TEST_F(RestApiTest, GetExistingLayouts) {
    WriteDefaultLayouts();
    auto existing_layouts = _frontend_server->GetExistingObjects("layout");
    EXPECT_EQ(existing_layouts["test_layout"], example_layout);
    EXPECT_EQ(existing_layouts["test_layout2"], example_layout);
}

TEST_F(RestApiTest, DeleteLayout) {
    WriteDefaultLayouts();
    json body = {{"layoutName", "test_layout"}};
    auto status = _frontend_server->ClearObjectFromString("layout", body.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_layouts = _frontend_server->GetExistingObjects("layout");
    EXPECT_TRUE(existing_layouts["test_layout"].is_null());
    EXPECT_EQ(existing_layouts["test_layout2"], example_layout);
}

TEST_F(RestApiTest, DeleteLayoutEmpty) {
    WriteDefaultLayouts();
    auto status = _frontend_server->ClearObjectFromString("layout", "");
    EXPECT_EQ(status, HTTP_400);
    auto existing_layouts = _frontend_server->GetExistingObjects("layout");
    EXPECT_EQ(existing_layouts["test_layout"], example_layout);
    EXPECT_EQ(existing_layouts["test_layout2"], example_layout);
}

TEST_F(RestApiTest, DeleteLayoutNotJson) {
    WriteDefaultLayouts();
    auto status = _frontend_server->ClearObjectFromString("layout", "this_is_not_a_json_string");
    EXPECT_EQ(status, HTTP_400);
    auto existing_layouts = _frontend_server->GetExistingObjects("layout");
    EXPECT_EQ(existing_layouts["test_layout"], example_layout);
    EXPECT_EQ(existing_layouts["test_layout2"], example_layout);
}

TEST_F(RestApiTest, DeleteLayoutIgnoresInvalidKeys) {
    WriteDefaultLayouts();
    json body = {{"another_weird_key", "hello"}};
    auto status = _frontend_server->ClearObjectFromString("layout", body.dump());
    EXPECT_EQ(status, HTTP_400);
    auto existing_layouts = _frontend_server->GetExistingObjects("layout");
    EXPECT_EQ(existing_layouts["test_layout"], example_layout);
    EXPECT_EQ(existing_layouts["test_layout2"], example_layout);
}

TEST_F(RestApiTest, DeleteLayoutMissingName) {
    WriteDefaultLayouts();
    json body = {{"layoutName", "thisLayoutIsDefinitelyMissing"}};
    auto status = _frontend_server->ClearObjectFromString("layout", body.dump());
    EXPECT_EQ(status, HTTP_400);
    auto existing_layouts = _frontend_server->GetExistingObjects("layout");
    EXPECT_EQ(existing_layouts["test_layout"], example_layout);
    EXPECT_EQ(existing_layouts["test_layout2"], example_layout);
}

TEST_F(RestApiTest, SetLayout) {
    json body = {{"layoutName", "created_layout"}, {"layout", example_layout}};
    auto status = _frontend_server->SetObjectFromString("layout", body.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_layouts = _frontend_server->GetExistingObjects("layout");
    EXPECT_EQ(existing_layouts["created_layout"], example_layout);
    EXPECT_TRUE(existing_layouts["test_layout2"].is_null());
}

TEST_F(RestApiTest, SetLayoutNotJson) {
    auto status = _frontend_server->SetObjectFromString("layout", "this_is_not_a_json_string");
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, SetLayoutInvalidResult) {
    // Wrong type
    json body = {{"layoutName", "created_layout"}, {"layout", {"docked", 3}}};
    auto status = _frontend_server->SetObjectFromString("layout", body.dump());
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, SetLayoutReadOnly) {
    json body = {{"layoutName", "created_layout"}, {"layout", example_layout}};
    auto status = _frontend_server_read_only_mode->SetObjectFromString("layout", body.dump());
    EXPECT_EQ(status, HTTP_400);

    WriteDefaultLayouts();
    body = {{"layoutName", "test_layout"}};
    status = _frontend_server_read_only_mode->ClearObjectFromString("layout", body.dump());
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, EmptyStartingSnippets) {
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_TRUE(existing_snippets.empty());
}

TEST_F(RestApiTest, GetExistingSnippets) {
    WriteDefaultSnippets();
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_EQ(existing_snippets["test_snippet"], example_snippet);
    EXPECT_EQ(existing_snippets["test_snippet2"], example_snippet);
}

TEST_F(RestApiTest, GetGlobalSnippets) {
    WriteDefaultGlobalSnippets();
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_TRUE(existing_snippets["global_snippet"]["siteScoped"] == true);
}

TEST_F(RestApiTest, GlobalSnippetsMergeWithUserSnippets) {
    WriteDefaultGlobalSnippets();
    WriteDefaultSnippets();
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_TRUE(existing_snippets["global_snippet"]["siteScoped"] == true);
    EXPECT_EQ(existing_snippets["test_snippet"], example_snippet);
}

TEST_F(RestApiTest, UserSnippetsOverrideGlobalSnippets) {
    // A global snippet that shares a name with a user snippet
    fs::create_directories(global_snippets_path);
    std::ofstream((global_snippets_path / "test_snippet.json").string()) << example_snippet.dump(4);
    WriteDefaultSnippets();
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    // The user snippet wins, so it is not marked site-scoped
    EXPECT_TRUE(existing_snippets["test_snippet"]["siteScoped"].is_null());
}

TEST_F(RestApiTest, GlobalSnippetsOnlyApplyToSnippets) {
    // Site-wide scoping must not leak into other object types
    auto global_layouts_path = test_user_folder / "system_config/layouts";
    fs::create_directories(global_layouts_path);
    std::ofstream((global_layouts_path / "global_layout.json").string()) << example_layout.dump(4);
    auto existing_layouts = _frontend_server->GetExistingObjects("layout");
    EXPECT_TRUE(existing_layouts["global_layout"].is_null());
}

TEST_F(RestApiTest, GlobalSnippetThatIsNotAnObjectIsSkipped) {
    WriteDefaultGlobalSnippets();
    std::ofstream((global_snippets_path / "array.json").string()) << "[1]";
    std::ofstream((global_snippets_path / "string.json").string()) << "\"code\"";
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_EQ(existing_snippets.size(), 1);
    EXPECT_TRUE(existing_snippets.contains("global_snippet"));
}

TEST_F(RestApiTest, UnreadableGlobalSnippetFolderIsSkipped) {
    WriteDefaultGlobalSnippets();
    WriteDefaultSnippets();
    fs::permissions(global_snippets_path, fs::perms::none);
    json existing_snippets;
    EXPECT_NO_THROW(existing_snippets = _frontend_server->GetExistingObjects("snippet"));
    fs::permissions(global_snippets_path, fs::perms::owner_all);
    EXPECT_TRUE(existing_snippets.contains("test_snippet"));
}

TEST_F(RestApiTest, GlobalSnippetWithInvalidNameIsSkipped) {
    WriteDefaultGlobalSnippets();
    // Latin-1 e acute, which is not valid UTF-8
    std::ofstream file((global_snippets_path / "caf\xe9.json").string());
    if (!file) {
        GTEST_SKIP() << "The file system only accepts names in UTF-8";
    }
    file << example_snippet.dump(4);
    file.close();
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_NO_THROW(existing_snippets.dump());
    EXPECT_EQ(existing_snippets.size(), 1);
}

TEST_F(RestApiTest, UnreadableSnippetFileIsSkipped) {
    // A regular file that opens, but gives an I/O error when it is read
    if (!fs::exists("/proc/self/mem")) {
        GTEST_SKIP() << "Only Linux has a file that cannot be read";
    }
    WriteDefaultGlobalSnippets();
    fs::create_symlink("/proc/self/mem", global_snippets_path / "unreadable.json");
    json existing_snippets;
    EXPECT_NO_THROW(existing_snippets = _frontend_server->GetExistingObjects("snippet"));
    EXPECT_EQ(existing_snippets.size(), 1);
}

TEST_F(RestApiTest, UnreadableUserFolderIsAnError) {
    // The frontend resets the startup layout if it is missing from a list that looks complete
    fs::create_directories(layouts_path.parent_path());
    fs::create_symlink("layouts", layouts_path);
    EXPECT_THROW(_frontend_server->GetExistingObjects("layout"), fs::filesystem_error);
}

TEST_F(RestApiTest, NoGlobalSnippetsWithoutSystemDirectory) {
    // An empty system directory must not become the relative path "snippets"
    TestHttpServer server(nullptr, "/", "my_test_key", false, true, "", "");
    WriteDefaultGlobalSnippets();
    auto previous_directory = fs::current_path();
    fs::current_path(global_snippets_path.parent_path());
    auto existing_snippets = server.GetExistingObjects("snippet");
    fs::current_path(previous_directory);
    EXPECT_TRUE(existing_snippets.empty());
}

TEST_F(RestApiTest, InvalidUserSnippetDoesNotHideGlobalSnippet) {
    WriteDefaultGlobalSnippets();
    fs::create_directories(snippets_path);
    std::ofstream((snippets_path / "global_snippet.json").string()) << R"({"code": "no version"})";
    EXPECT_TRUE(_frontend_server->GetExistingObjects("snippet")["global_snippet"]["siteScoped"] == true);
}

TEST_F(RestApiTest, PreviousSnippetIsOnlyReadFromUserFolder) {
    fs::create_directories(global_snippets_path);
    std::ofstream((global_snippets_path / "_previous.json").string()) << example_snippet.dump(4);
    EXPECT_FALSE(_frontend_server->GetExistingObjects("snippet").contains("_previous"));
    fs::create_directories(snippets_path);
    std::ofstream((snippets_path / "_previous.json").string()) << example_snippet.dump(4);
    EXPECT_TRUE(_frontend_server->GetExistingObjects("snippet").contains("_previous"));
}

TEST_F(RestApiTest, DeleteGlobalSnippetKeepsUserFile) {
    // The user's file is malformed, so the list shows the site-wide snippet of the same name
    WriteDefaultGlobalSnippets();
    fs::create_directories(snippets_path);
    auto user_file = snippets_path / "global_snippet.json";
    std::ofstream(user_file.string()) << "{\"code\": \"my work\",}";
    json body = {{"snippetName", "global_snippet"}};
    EXPECT_EQ(_frontend_server->ClearObjectFromString("snippet", body.dump()), HTTP_400);
    EXPECT_TRUE(fs::exists(user_file));
}

TEST_F(RestApiTest, DeleteUserSnippetMarkedSiteScoped) {
    fs::create_directories(snippets_path);
    json copied_snippet = example_snippet;
    copied_snippet["siteScoped"] = true;
    std::ofstream((snippets_path / "copied.json").string()) << copied_snippet.dump(4);
    EXPECT_FALSE(_frontend_server->GetExistingObjects("snippet")["copied"].contains("siteScoped"));
    json body = {{"snippetName", "copied"}};
    EXPECT_EQ(_frontend_server->ClearObjectFromString("snippet", body.dump()), HTTP_200);
}

TEST_F(RestApiTest, DeleteSnippet) {
    WriteDefaultSnippets();
    json body = {{"snippetName", "test_snippet"}};
    auto status = _frontend_server->ClearObjectFromString("snippet", body.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_TRUE(existing_snippets["test_snippet"].is_null());
    EXPECT_EQ(existing_snippets["test_snippet2"], example_snippet);
}

TEST_F(RestApiTest, DeleteSnippetEmpty) {
    WriteDefaultSnippets();
    auto status = _frontend_server->ClearObjectFromString("snippet", "");
    EXPECT_EQ(status, HTTP_400);
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_EQ(existing_snippets["test_snippet"], example_snippet);
    EXPECT_EQ(existing_snippets["test_snippet2"], example_snippet);
}

TEST_F(RestApiTest, DeleteSnippetNotJson) {
    WriteDefaultSnippets();
    auto status = _frontend_server->ClearObjectFromString("snippet", "this_is_not_a_json_string");
    EXPECT_EQ(status, HTTP_400);
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_EQ(existing_snippets["test_snippet"], example_snippet);
    EXPECT_EQ(existing_snippets["test_snippet2"], example_snippet);
}

TEST_F(RestApiTest, DeleteSnippetIgnoresInvalidKeys) {
    WriteDefaultSnippets();
    json body = {{"another_weird_key", "hello"}};
    auto status = _frontend_server->ClearObjectFromString("snippet", body.dump());
    EXPECT_EQ(status, HTTP_400);
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_EQ(existing_snippets["test_snippet"], example_snippet);
    EXPECT_EQ(existing_snippets["test_snippet2"], example_snippet);
}

TEST_F(RestApiTest, DeleteSnippetMissingName) {
    WriteDefaultSnippets();
    json body = {{"snippetName", "thisSnippetIsDefinitelyMissing"}};
    auto status = _frontend_server->ClearObjectFromString("snippet", body.dump());
    EXPECT_EQ(status, HTTP_400);
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_EQ(existing_snippets["test_snippet"], example_snippet);
    EXPECT_EQ(existing_snippets["test_snippet2"], example_snippet);
}

TEST_F(RestApiTest, SetSnippet) {
    json body = {{"snippetName", "created_snippet"}, {"snippet", example_snippet}};
    auto status = _frontend_server->SetObjectFromString("snippet", body.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_snippets = _frontend_server->GetExistingObjects("snippet");
    EXPECT_EQ(existing_snippets["created_snippet"], example_snippet);
    EXPECT_TRUE(existing_snippets["test_snippet2"].is_null());
}

TEST_F(RestApiTest, SetSnippetNotJson) {
    auto status = _frontend_server->SetObjectFromString("snippet", "this_is_not_a_json_string");
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, SetSnippetInvalidResult) {
    // Missing required values
    json body = {{"snippetName", "created_snippet"}, {"snippet", {"code", "something"}}};
    auto status = _frontend_server->SetObjectFromString("snippet", body.dump());
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, SetSnippetReadOnly) {
    json body = {{"snippetName", "created_snippet"}, {"snippet", example_snippet}};
    auto status = _frontend_server_read_only_mode->SetObjectFromString("snippet", body.dump());
    EXPECT_EQ(status, HTTP_400);

    WriteDefaultSnippets();
    body = {{"snippetName", "test_snippet"}};
    status = _frontend_server_read_only_mode->ClearObjectFromString("snippet", body.dump());
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, EmptyStartingWorkspaces) {
    auto existing_workspaces = _frontend_server->GetExistingObjects("workspace");
    EXPECT_TRUE(existing_workspaces.empty());
}

TEST_F(RestApiTest, GetExistingWorkspaceList) {
    WriteDefaultWorkspaces();
    auto existing_workspaces = _frontend_server->GetExistingObjectList("workspace");
    EXPECT_EQ(existing_workspaces[0]["name"], "test_workspace");
    EXPECT_EQ(existing_workspaces[1]["name"], "test_workspace2");
    EXPECT_EQ(existing_workspaces[2]["name"], "test_workspace3");
}

TEST_F(RestApiTest, GetExistingWorkspace) {
    WriteDefaultWorkspaces();
    auto existing_workspace = _frontend_server->GetExistingObject("workspace", "test_workspace");
    EXPECT_EQ(existing_workspace, example_workspace);
}

TEST_F(RestApiTest, GetMissingWorkspace) {
    WriteDefaultWorkspaces();
    auto existing_workspace = _frontend_server->GetExistingObject("workspace", "this is a missing workspace");
    // Missing workspace results in an empty JSON object
    EXPECT_EQ(existing_workspace, nullptr);
}

TEST_F(RestApiTest, DeleteWorkspace) {
    WriteDefaultWorkspaces();
    json body = {{"workspaceName", "test_workspace"}};
    auto status = _frontend_server->ClearObjectFromString("workspace", body.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_workspaces = _frontend_server->GetExistingObjects("workspace");
    EXPECT_TRUE(existing_workspaces["test_workspace"].is_null());
    EXPECT_EQ(existing_workspaces["test_workspace2"], example_workspace);
}

TEST_F(RestApiTest, DeleteWorkspaceEmpty) {
    WriteDefaultWorkspaces();
    auto status = _frontend_server->ClearObjectFromString("workspace", "");
    EXPECT_EQ(status, HTTP_400);
    auto existing_workspaces = _frontend_server->GetExistingObjects("workspace");
    EXPECT_EQ(existing_workspaces["test_workspace"], example_workspace);
    EXPECT_EQ(existing_workspaces["test_workspace2"], example_workspace);
}

TEST_F(RestApiTest, DeleteWorkspaceNotJson) {
    WriteDefaultWorkspaces();
    auto status = _frontend_server->ClearObjectFromString("workspace", "this_is_not_a_json_string");
    EXPECT_EQ(status, HTTP_400);
    auto existing_workspaces = _frontend_server->GetExistingObjects("workspace");
    EXPECT_EQ(existing_workspaces["test_workspace"], example_workspace);
    EXPECT_EQ(existing_workspaces["test_workspace2"], example_workspace);
}

TEST_F(RestApiTest, DeleteWorkspaceIgnoresInvalidKeys) {
    WriteDefaultWorkspaces();
    json body = {{"another_weird_key", "hello"}};
    auto status = _frontend_server->ClearObjectFromString("workspace", body.dump());
    EXPECT_EQ(status, HTTP_400);
    auto existing_workspaces = _frontend_server->GetExistingObjects("workspace");
    EXPECT_EQ(existing_workspaces["test_workspace"], example_workspace);
    EXPECT_EQ(existing_workspaces["test_workspace2"], example_workspace);
}

TEST_F(RestApiTest, DeleteWorkspaceMissingName) {
    WriteDefaultWorkspaces();
    json body = {{"workspaceName", "thisWorkspaceIsDefinitelyMissing"}};
    auto status = _frontend_server->ClearObjectFromString("workspace", body.dump());
    EXPECT_EQ(status, HTTP_400);
    auto existing_workspaces = _frontend_server->GetExistingObjects("workspace");
    EXPECT_EQ(existing_workspaces["test_workspace"], example_workspace);
    EXPECT_EQ(existing_workspaces["test_workspace2"], example_workspace);
}

TEST_F(RestApiTest, SetWorkspace) {
    json body = {{"workspaceName", "created_workspace"}, {"workspace", example_workspace}};
    auto status = _frontend_server->SetObjectFromString("workspace", body.dump());
    EXPECT_EQ(status, HTTP_200);
    auto existing_workspaces = _frontend_server->GetExistingObjects("workspace");
    EXPECT_EQ(existing_workspaces["created_workspace"], example_workspace);
    EXPECT_TRUE(existing_workspaces["test_workspace2"].is_null());
}

TEST_F(RestApiTest, SetWorkspaceNotJson) {
    auto status = _frontend_server->SetObjectFromString("workspace", "this_is_not_a_json_string");
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, SetWorkspaceInvalidResult) {
    // Missing required values
    json body = {{"workspaceName", "created_workspace"}, {"workspace", {{"workspaceVersion", 1}}}};
    auto status = _frontend_server->SetObjectFromString("workspace", body.dump());
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, SetWorkspaceReadOnly) {
    json body = {{"workspaceName", "created_workspace"}, {"workspace", example_workspace}};
    auto status = _frontend_server_read_only_mode->SetObjectFromString("workspace", body.dump());
    EXPECT_EQ(status, HTTP_400);

    WriteDefaultWorkspaces();
    body = {{"workspaceName", "test_workspace"}};
    status = _frontend_server_read_only_mode->ClearObjectFromString("workspace", body.dump());
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, SetSnippetNameIsNotAPath) {
    std::string outside(test_user_folder / "outside");
    std::vector<std::string> names({"../../outside", outside, "created_snippet\0"s});
    for (auto& name : names) {
        json body = {{"snippetName", name}, {"snippet", example_snippet}};
        EXPECT_EQ(_frontend_server->SetObjectFromString("snippet", body.dump()), HTTP_400);
    }
    EXPECT_FALSE(fs::exists(outside + ".json"));
    EXPECT_FALSE(fs::exists(snippets_path / "created_snippet"));
}

TEST_F(RestApiTest, GetWorkspaceNameIsNotAPath) {
    std::string outside(test_user_folder / "outside");
    WriteDefaultWorkspaces();
    std::ofstream(outside + ".json") << example_workspace.dump();
    std::vector<std::string> names({"../../outside", outside, "bad_workspace_name\0"s});
    for (auto& name : names) {
        EXPECT_EQ(_frontend_server->GetExistingObject("workspace", name), nullptr);
    }
}

TEST_F(RestApiTest, DeleteSnippetNameIsNotAPath) {
    std::string outside(test_user_folder / "outside");
    WriteDefaultSnippets();
    std::ofstream(outside + ".json") << example_snippet.dump();
    std::vector<std::string> names({"../../outside", outside, "bad_snippet_name\0"s});
    for (auto& name : names) {
        json body = {{"snippetName", name}};
        EXPECT_EQ(_frontend_server->ClearObjectFromString("snippet", body.dump()), HTTP_400);
    }
    EXPECT_TRUE(fs::exists(outside + ".json"));
    EXPECT_TRUE(fs::exists(snippets_path / "bad_snippet_name"));
}

TEST_F(RestApiTest, SendScriptingRequest) {
    json body = {{"session_id", 1}, {"path", ""}, {"action", "openFile"}, {"parameters", {"/path/to/directory", "filename.hdf5", ""}},
        {"async", false}, {"return_path", "frameInfo.fileId"}};

    int last_session_id(0);
    std::string last_target;
    std::string last_action;
    std::string last_parameters;
    bool last_async(true);
    std::string last_return_path;

    int requested_session_id(1);

    const std::vector<json> return_paths = {
        "frameInfo.fileId",
        json::array({"id", "type"}),
        json({{"id", "frameInfo.fileId"}, {"label", "name"}}),
        true,
        nullptr,
        42,
    };

    for (const auto& return_path : return_paths) {
        body["return_path"] = return_path;
        auto status = _frontend_server->SendScriptingRequest(
            body.dump(), requested_session_id, [](const bool&, const std::string&, const std::string&) {}, []() {},
            [&](int& session_id, uint32_t& scripting_request_id, std::string& target, std::string& action, std::string& parameters,
                bool& async, std::string& parsed_return_path, ScriptingResponseCallback callback,
                ScriptingSessionClosedCallback session_closed_callback) {
                last_session_id = session_id;
                last_target = target;
                last_action = action;
                last_parameters = parameters;
                last_async = async;
                last_return_path = parsed_return_path;

                return true;
            });
        EXPECT_EQ(status, HTTP_200);
        EXPECT_EQ(last_session_id, 1);
        EXPECT_EQ(last_target, "");
        EXPECT_EQ(last_action, "openFile");
        EXPECT_EQ(last_parameters, body["parameters"].dump());
        EXPECT_FALSE(last_async);
        EXPECT_EQ(last_return_path, return_path.is_string() ? return_path.get<std::string>() : return_path.dump());
    }
}

TEST_F(RestApiTest, SendScriptingRequestSessionNotFound) {
    json body = {{"session_id", 1}, {"path", ""}, {"action", "openFile"}, {"parameters", {"/path/to/directory", "filename.hdf5", ""}},
        {"async", false}, {"return_path", "frameInfo.fileId"}};

    int requested_session_id(1);

    auto status = _frontend_server->SendScriptingRequest(
        body.dump(), requested_session_id, [](const bool&, const std::string&, const std::string&) {}, []() {},
        [&](int& session_id, uint32_t& scripting_request_id, std::string& target, std::string& action, std::string& parameters, bool& async,
            std::string& return_path, ScriptingResponseCallback callback,
            ScriptingSessionClosedCallback session_closed_callback) { return false; });
    EXPECT_EQ(status, HTTP_404);
}

TEST_F(RestApiTest, SendScriptingRequestBadJson) {
    int requested_session_id(1);

    auto status = _frontend_server->SendScriptingRequest(
        "this isn't valid json", requested_session_id, [](const bool&, const std::string&, const std::string&) {}, []() {},
        [&](int& session_id, uint32_t& scripting_request_id, std::string& target, std::string& action, std::string& parameters, bool& async,
            std::string& return_path, ScriptingResponseCallback callback,
            ScriptingSessionClosedCallback session_closed_callback) { return true; });
    EXPECT_EQ(status, HTTP_400);
}

TEST_F(RestApiTest, SendScriptingRequestServerError) {
    json body = {{"session_id", 1}, {"path", ""}, {"action", "openFile"}, {"parameters", {"/path/to/directory", "filename.hdf5", ""}},
        {"async", false}, {"return_path", "frameInfo.fileId"}};

    int requested_session_id(1);

    auto status = _frontend_server->SendScriptingRequest(
        body.dump(), requested_session_id, [](const bool&, const std::string&, const std::string&) {}, []() {},
        [&](int& session_id, uint32_t& scripting_request_id, std::string& target, std::string& action, std::string& parameters, bool& async,
            std::string& return_path, ScriptingResponseCallback callback, ScriptingSessionClosedCallback session_closed_callback) {
            throw std::runtime_error("Something went wrong!");
            return true;
        });
    EXPECT_EQ(status, HTTP_500);
}

TEST_F(RestApiTest, OnScriptingResponse) {
    std::string response_buffer;
    json response = {{"some", "valid"}, {"json", "data"}};
    auto status = _frontend_server->OnScriptingResponse(response_buffer, true, "", response.dump());
    EXPECT_EQ(status, HTTP_200);
    auto response_obj = json::parse(response_buffer);
    EXPECT_EQ(response_obj["success"], true);
    EXPECT_EQ(response_obj["response"], response);
    EXPECT_EQ(response_obj.contains("message"), false);
}

TEST_F(RestApiTest, OnScriptingResponseFailure) {
    std::string response_buffer;
    auto status = _frontend_server->OnScriptingResponse(response_buffer, false, "Action failed", "");
    EXPECT_EQ(status, HTTP_200);
    auto response_obj = json::parse(response_buffer);
    EXPECT_EQ(response_obj["success"], false);
    EXPECT_EQ(response_obj["message"], "Action failed");
    EXPECT_EQ(response_obj.contains("response"), false);
}

TEST_F(RestApiTest, OnScriptingResponseBadResponse) {
    std::string response_buffer;
    auto status = _frontend_server->OnScriptingResponse(response_buffer, true, "", "This isn't json.");
    EXPECT_EQ(status, HTTP_500);
}
