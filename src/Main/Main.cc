/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <chrono>
#include <thread>
#include <vector>

#include <signal.h>

#include "Exit.h"
#include "FileList/FileListHandler.h"
#include "HttpServer/HttpServer.h"
#include "Logger/CartaLogSink.h"
#include "Logger/Logger.h"
#include "ProgramSettings.h"
#include "RuntimeFile.h"
#include "Session/OnMessageTask.h"
#include "Session/SessionManager.h"
#include "ThreadManager/ThreadManager.h"
#include "Util/App.h"
#include "Util/FileSystem.h"
#include "Util/Token.h"
#include "WebBrowser.h"

#include <casacore/casa/Logging/LogIO.h>
#include <casacore/casa/Logging/NullLogSink.h>

// Entry point. Parses command line arguments and starts server listening
int main(int argc, char* argv[]) {
    std::shared_ptr<FileListHandler> file_list_handler;
    std::unique_ptr<HttpServer> http_server;
    std::shared_ptr<SessionManager> session_manager;
    std::shared_ptr<carta::RuntimeFile> runtime_file;

    try {
        carta::InstallExitHandlers();

        // Main
        auto& settings = ProgramSettings::Initialise(argc, argv);

        if (settings.help || settings.version) {
            exit(0);
        }

        carta::logger::InitLogger();
        settings.FlushMessages(); // flush log messages produced during Program Settings setup

        // Send casacore log messages (global and local) to sink.
        // CartaLogSink sends messages to spdlog, NullLogSink discards messages.
        casacore::LogSinkInterface* carta_log_sink(nullptr);
        switch (settings.verbosity) {
            case 0:
                carta_log_sink = new casacore::NullLogSink();
                break;
            case 1:
            case 2:
                carta_log_sink = new CartaLogSink(casacore::LogMessage::SEVERE);
                break;
            case 3:
                carta_log_sink = new CartaLogSink(casacore::LogMessage::WARN);
                break;
            case 4:
            case 5:
            default:
                carta_log_sink = new CartaLogSink(casacore::LogMessage::NORMAL);
        }
        casacore::LogSink::globalSink(carta_log_sink);

        if (settings.wait_time >= 0) {
            Session::SetExitTimeout(settings.wait_time);
        }

        if (settings.init_wait_time >= 0) {
            Session::SetInitExitTimeout(settings.init_wait_time);
        }

        std::string executable_path;
        bool have_executable_path(FindExecutablePath(executable_path));

        if (!have_executable_path) {
            spdlog::warn("Could not determine the full path to the backend executable.");
            executable_path = "carta_backend";
        }

        spdlog::info("{}: Version {}", executable_path, VERSION_ID);

        if (!CheckFolderPaths(settings.top_level_folder, settings.starting_folder)) {
            carta::logger::FlushLogFile();
            return 1;
        }

        std::string auth_token = "";

        if (!settings.debug_no_auth) {
            auto env_entry = getenv("CARTA_AUTH_TOKEN");
            if (env_entry) {
                auth_token = env_entry;
            } else {
                auth_token = NewAuthToken();
            }
        }

        if (settings.controller_deployment) {
            Session::SetControllerDeploymentFlag(settings.controller_deployment);
        }

        carta::ThreadManager::StartEventHandlingThreads(settings.event_thread_count);
        carta::ThreadManager::SetThreadLimit(settings.omp_thread_count);

        // One FileListHandler works for all sessions.
        file_list_handler = std::make_shared<FileListHandler>(settings.top_level_folder, settings.starting_folder);

        // Session manager
        session_manager = make_shared<SessionManager>(settings, auth_token, file_list_handler);
        carta::OnMessageTask::SetSessionManager(session_manager);

        // HTTP server

        std::string url_prefix(settings.http_url_prefix);
        if (!settings.no_frontend || !settings.no_database || settings.enable_scripting) {
            fs::path frontend_path;

            if (!settings.no_frontend) {
                if (!settings.frontend_folder.empty()) {
                    frontend_path = settings.frontend_folder;
                } else if (have_executable_path) {
                    fs::path executable_parent = fs::path(executable_path).parent_path();
                    frontend_path = executable_parent / CARTA_DEFAULT_FRONTEND_FOLDER;
                } else {
                    spdlog::warn(
                        "Failed to determine the default location of the CARTA frontend. Please specify a custom location using the "
                        "frontend_folder argument.");
                }
            }
            if (!frontend_path.empty()) {
                frontend_path = fs::absolute(frontend_path);
            }

            if (!url_prefix.empty()) {
                std::regex allowed_prefix("[0-9A-Za-z+/@_-]*");
                if (!std::regex_match(url_prefix, allowed_prefix)) {
                    spdlog::warn(
                        "Ignoring invalid custom HTTP URL prefix '{}'. The prefix may only contain the following characters: [0-9], [A-Z], "
                        "[a-z], +, -, /, @, _.",
                        url_prefix);
                    url_prefix = "";
                } else {
                    // normalize prefix by stripping leading and trailing slashes, and adding a single leading slash
                    std::regex normalized_prefix("^/*(.*?)/*$");
                    url_prefix = std::regex_replace(url_prefix, normalized_prefix, "/$1");
                    spdlog::info("Using custom HTTP URL prefix '{}'.", url_prefix);
                }
            }

            http_server =
                std::make_unique<HttpServer>(session_manager, frontend_path, settings.user_directory, auth_token, settings.read_only_mode,
                    !settings.no_frontend, !settings.no_database, settings.enable_scripting, !settings.no_runtime_config, url_prefix);
            http_server->RegisterRoutes();

            if (!settings.no_frontend && !http_server->CanServeFrontend()) {
                spdlog::warn("Failed to host the CARTA frontend. Please specify a custom location using the frontend_folder argument.");
            }
        }

        int port(-1);
        if (session_manager->Listen(settings.host, settings.port, DEFAULT_SOCKET_PORT, port)) {
            // Scripts on this computer find the backend in the runtime file. A controller has its own scripting interface.
            if (settings.enable_scripting && !settings.controller_deployment && !settings.read_only_mode) {
                try {
                    carta::RuntimeFile::Contents contents;
                    contents.pid = getpid();
                    contents.hostname = carta::RuntimeFile::Hostname();
                    contents.started_at = carta::RuntimeFile::UtcTimestamp(std::chrono::system_clock::now());
                    contents.url = carta::RuntimeFile::LocalUrl(settings.host, port, url_prefix);
                    contents.port = port;
                    contents.url_prefix = url_prefix;
                    contents.token = auth_token;
                    contents.version = VERSION_ID;
                    contents.backend_platform = carta::RuntimeFile::BackendPlatform();
                    contents.wsl_distribution = carta::RuntimeFile::WslDistribution();
                    contents.top_level_folder = fs::absolute(settings.top_level_folder).lexically_normal().string();
                    contents.starting_folder = fs::absolute(settings.starting_folder).lexically_normal().string();
                    contents.boot_id = carta::RuntimeFile::BootId();

                    auto runtime_directory = settings.user_directory / "runtime";
                    carta::RuntimeFile::RemoveStaleFiles(runtime_directory, contents.hostname, contents.boot_id);
                    // Never deleted, because a signal handler can remove the file until the process ends
                    runtime_file = std::shared_ptr<carta::RuntimeFile>(
                        new carta::RuntimeFile(runtime_directory, contents), [](carta::RuntimeFile*) {});
                    carta::RuntimeFile::SetCurrent(runtime_file.get());
                    if (runtime_file->Write()) {
                        session_manager->SetRuntimeFile(runtime_file);
                    }
                } catch (const std::exception& e) {
                    spdlog::warn("Could not write the runtime file: {}", e.what());
                }
            }

            string start_info = fmt::format("Listening on port {} with top level folder {}, starting folder {}", port,
                settings.top_level_folder, settings.starting_folder);
            if (settings.omp_thread_count > 0) {
                start_info += fmt::format(", and {} OpenMP worker threads", settings.omp_thread_count);
            } else {
                start_info += fmt::format(". The number of OpenMP worker threads will be handled automatically.");
            }
            spdlog::info(start_info);

            if (http_server) {
                string default_host_string = settings.host;
                if (default_host_string.empty() || default_host_string == "0.0.0.0") {
                    auto server_ip_entry = getenv("SERVER_IP");
                    if (server_ip_entry) {
                        default_host_string = server_ip_entry;
                    } else {
                        default_host_string = "localhost";
                    }
                }

                string base_url = fmt::format("http://{}:{}{}", default_host_string, port, url_prefix);

                if (!settings.no_frontend && http_server->CanServeFrontend()) {
                    string frontend_url = base_url;

                    string query_url("/");

                    if (!auth_token.empty()) {
                        query_url += fmt::format("?token={}", auth_token);
                    }

                    auto file_query_url = HttpServer::GetFileUrlString(settings.files);

                    if (!file_query_url.empty()) {
                        query_url += (auth_token.empty() ? "?" : "&") + file_query_url;
                    }

                    frontend_url += query_url;

                    if (!settings.no_browser) {
                        WebBrowser wb(frontend_url, settings.browser);
                        if (!wb.Status()) {
                            spdlog::warn(wb.Error());
                        }
                    }
                    spdlog::info("CARTA is accessible at {}", frontend_url);
                }

                if (!settings.no_database) {
                    string database_url = base_url + "/api/database/...";
                    spdlog::debug("The CARTA database API is accessible at {}", database_url);
                }

                if (settings.enable_scripting) {
                    string scripting_url = base_url + "/api/scripting/action";
                    spdlog::debug("To use the CARTA scripting interface, send POST requests to {}", scripting_url);
                }
            }

            // casacore resolves library names from image files against the working directory
            fs::current_path("/");

            session_manager->RunApp();
        }
    } catch (exception& e) {
        carta::RuntimeFile::RemoveCurrent();
        spdlog::critical("{}", e.what());
        carta::logger::FlushLogFile();
        return 1;
    } catch (...) {
        carta::RuntimeFile::RemoveCurrent();
        spdlog::critical("Unknown error");
        carta::logger::FlushLogFile();
        return 1;
    }

    carta::RuntimeFile::RemoveCurrent();
    carta::logger::FlushLogFile();
    return 0;
}
