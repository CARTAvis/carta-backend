/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_HTTPSERVER_HTTPSERVER_H_
#define CARTA_SRC_HTTPSERVER_HTTPSERVER_H_

#include <chrono>
#include <string>

#include <uWebSockets/App.h>
#include <nlohmann/json.hpp>

#include "Session/SessionManager.h"
#include "Util/FileSystem.h"

namespace carta {
#define HTTP_200 "200 OK"
#define HTTP_400 "400 Bad Request"
#define HTTP_404 "404 Not Found"
#define HTTP_403 "403 Forbidden"
#define HTTP_500 "500 Internal Server Error"
#define HTTP_501 "501 Not Implemented"

typedef uWS::HttpRequest Req;
typedef uWS::HttpResponse<false> Res;
typedef std::function<bool(int&, uint32_t&, std::string&, std::string&, std::string&, bool&, std::string&, ScriptingResponseCallback,
    ScriptingSessionClosedCallback)>
    ScriptingRequestHandler;

class HttpServer {
public:
    HttpServer(std::shared_ptr<SessionManager> session_manager, fs::path root_folder, fs::path user_directory, std::string auth_token,
        bool read_only_mode = false, bool enable_frontend = true, bool enable_database = true, bool enable_scripting = false,
        bool enable_runtime_config = true, std::string url_prefix = "", fs::path system_directory = "/etc/carta");
    bool CanServeFrontend() {
        return _frontend_found;
    }

    void RegisterRoutes();
    static std::string GetFileUrlString(std::vector<std::string> files);

protected:
    nlohmann::json GetRuntimeConfig() const;
    nlohmann::json GetExistingPreferences();
    std::string_view UpdatePreferencesFromString(const std::string& buffer);
    std::string_view ClearPreferencesFromString(const std::string& buffer);
    nlohmann::json GetExistingObjectList(const std::string& object_type);
    nlohmann::json GetObjectFromPath(const fs::path& path, const std::string& object_type);
    nlohmann::json GetObjectsFromFolder(const fs::path& object_folder, const std::string& object_type, std::error_code& folder_error);
    nlohmann::json GetExistingObjects(const std::string& object_type);
    nlohmann::json GetExistingObject(const std::string& object_type, const std::string& object_name);
    std::string_view SetObjectFromString(const std::string& object_type, const std::string& buffer);
    std::string_view ClearObjectFromString(const std::string& object_type, const std::string& buffer);
    std::string_view SendScriptingRequest(const std::string& buffer, int& session_id, ScriptingResponseCallback callback,
        ScriptingSessionClosedCallback session_closed_callback, ScriptingRequestHandler request_handler);
    std::string_view OnScriptingResponse(
        std::string& response_buffer, const bool& success, const std::string& message, const std::string& response);
    void OnScriptingAbort(int session_id, uint32_t scripting_request_id);

private:
    static bool IsValidFrontendFolder(fs::path folder);
    bool IsAuthenticated(Req* req);
    void AddNoCacheHeaders(Res* res);
    void AddCorsHeaders(Res* res);

    void NormalisePreferences(nlohmann::json& obj);
    bool ValidatePreferences(nlohmann::json& obj);
    bool ValidateObject(const std::string& object_type, nlohmann::json& obj);

    bool WritePreferencesFile(nlohmann::json& obj);
    void WritePreferencesBackup();
    fs::path GetObjectPath(const std::string& object_type, const std::string& object_name);
    bool WriteObjectFile(const std::string& object_type, const std::string& object_name, nlohmann::json& obj);
    void WaitForData(Res* res, Req* req, const std::function<void(const std::string&)>& callback);

    void HandleStaticRequest(Res* res, Req* req);
    void HandleGetConfig(Res* res, Req* req);
    void HandleGetPreferences(Res* res, Req* req);
    void HandleSetPreferences(Res* res, Req* req);
    void HandleClearPreferences(Res* res, Req* req);
    void HandleGetObjectList(const std::string& object_type, Res* res, Req* req);
    void HandleGetObject(const std::string& object_type, Res* res, Req* req);
    void HandleGetObjects(const std::string& object_type, Res* res, Req* req);
    void HandleSetObject(const std::string& object_type, Res* res, Req* req);
    void HandleClearObject(const std::string& object_type, Res* res, Req* req);
    void HandleScriptingAction(Res* res, Req* req);
    void NotImplemented(Res* res, Req* req);
    void DefaultSuccess(Res* res, Req* req);

    fs::path _http_root_folder;
    fs::path _config_folder;
    fs::path _system_directory;
    bool _frontend_found;
    std::string _auth_token;
    bool _read_only_mode;
    bool _enable_frontend;
    bool _enable_database;
    bool _enable_scripting;
    bool _enable_runtime_config;
    std::string _url_prefix;
    std::shared_ptr<SessionManager> _session_manager;
    static uint32_t _scripting_request_id;
};

} // namespace carta
#endif // CARTA_SRC_HTTPSERVER_HTTPSERVER_H_
