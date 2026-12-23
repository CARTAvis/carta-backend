/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "Session.h"

#include <signal.h>
#include <sys/time.h>
#include <algorithm>
#include <chrono>
#include <limits>
#include <memory>
#include <thread>
#include <tuple>
#include <unordered_set>
#include <vector>

#include <casacore/casa/OS/File.h>
#include <zstd.h>

#include "DataStream/Compression.h"
#include "FileList/FileExtInfoLoader.h"
#include "FileList/FileInfoLoader.h"
#include "FileList/FitsHduList.h"
#include "ImageData/CompressedFits.h"
#include "ImageData/FitsLoader.h"
#include "ImageGenerators/ImageGenerator.h"
#include "Logger/Logger.h"
#include "OnMessageTask.h"
#include "ThreadManager/ThreadManager.h"
#include "Timer/Timer.h"
#include "Util/App.h"
#include "Util/File.h"
#include "Util/Message.h"
#include "Util/RemoteFiles.h"

#ifdef _ARM_ARCH_
#include <sse2neon/sse2neon.h>
#else
#include <xmmintrin.h>
#endif

using namespace carta;

volatile int Session::_num_sessions = 0;
int Session::_exit_after_num_seconds = 5;
bool Session::_exit_when_all_sessions_closed = false;
bool Session::_controller_deployment = false;
std::thread* Session::_animation_thread = nullptr;

Session::Session(uWS::WebSocket<false, true, PerSocketData>* ws, uWS::Loop* loop, uint32_t id, std::string address,
    std::shared_ptr<FileListHandler> file_list_handler)
    : _socket(ws),
      _loop(loop),
      _id(id),
      _address(address),
      _file_list_handler(file_list_handler),
      _loaders(LOADER_CACHE_SIZE),
      _remote_file_index(-1),
      _table_controller(std::make_unique<TableController>()),
      _region_handler(nullptr),
      _animation_object(nullptr),
      _animation_active(false),
      _stokes_files_connector(nullptr),
      _channel_map_settings(nullptr),
      _histogram_progress(1.0),
      _ref_count(0),
      _sync_id(0),
      _animation_id(0),
      _connected(true),
      _cursor_settings(this) {
    auto& settings = ProgramSettings::GetInstance();
    _top_level_folder = settings.top_level_folder;
    _read_only_mode = settings.read_only_mode;
    _enable_scripting = settings.enable_scripting;

    ++_num_sessions;
    UpdateLastMessageTimestamp();
    spdlog::info("{} ::Session ({}:{})", fmt::ptr(this), _id, _num_sessions);
}

static int __exit_backend_timer = 0;

void ExitNoSessions(int s) {
    if (Session::NumberOfSessions() > 0) {
        struct sigaction sig_handler;
        sig_handler.sa_handler = nullptr;
        sigemptyset(&sig_handler.sa_mask);
        sig_handler.sa_flags = 0;
        sigaction(SIGINT, &sig_handler, nullptr);
    } else {
        --__exit_backend_timer;
        if (!__exit_backend_timer) {
            spdlog::info("No sessions timeout.");
            ThreadManager::ExitEventHandlingThreads();
            logger::FlushLogFile();
            exit(0);
        }
        alarm(1);
    }
}

Session::~Session() {
    --_num_sessions;
    spdlog::debug("{} ~Session : num sessions = {}", fmt::ptr(this), _num_sessions);
    if (!_num_sessions) {
        spdlog::info("No remaining sessions.");
        if (_exit_when_all_sessions_closed) {
            if (_exit_after_num_seconds == 0) {
                spdlog::debug("Exiting due to no sessions remaining");
                logger::FlushLogFile();
                __exit_backend_timer = 1;
            } else {
                __exit_backend_timer = _exit_after_num_seconds;
            }
            struct sigaction sig_handler;
            sig_handler.sa_handler = ExitNoSessions;
            sigemptyset(&sig_handler.sa_mask);
            sig_handler.sa_flags = 0;
            sigaction(SIGALRM, &sig_handler, nullptr);
            struct itimerval itimer;
            itimer.it_interval.tv_sec = 0;
            itimer.it_interval.tv_usec = 0;
            itimer.it_value.tv_sec = 0;
            itimer.it_value.tv_usec = 5;
            setitimer(ITIMER_REAL, &itimer, nullptr);
        }
    }
    logger::FlushLogFile();
}

void Session::SetExitTimeout(int secs) {
    _exit_after_num_seconds = secs;
    _exit_when_all_sessions_closed = true;
}

void Session::SetInitExitTimeout(int secs) {
    __exit_backend_timer = secs;
    struct sigaction sig_handler;
    sig_handler.sa_handler = ExitNoSessions;
    sigemptyset(&sig_handler.sa_mask);
    sig_handler.sa_flags = 0;
    sigaction(SIGALRM, &sig_handler, nullptr);
    alarm(1);
}

void Session::WaitForTaskCancellation() {
    _connected = false;
    {
        std::lock_guard<std::mutex> guard(_stats_queue_mutex);
        _queued_stats_requirements.clear();
        _queued_stats_data.clear();
    }
    for (auto& frame : _frames) {
        frame.second->WaitForTaskCancellation(); // call to stop Frame's jobs and wait for jobs finished
    }
    _base_context.cancel_group_execution();
    _histogram_context.cancel_group_execution();
    if (_animation_object) {
        if (!_animation_object->_stop_called) {
            _animation_object->_stop_called = true; // stop the animation
        }
        _animation_object->CancelExecution();
    }
    if (_channel_map_settings) {
        _channel_map_settings->RemoveFile(ALL_FILES);
    }
}

void Session::ConnectCalled() {
    _connected = true;
    _base_context.reset();
    _histogram_context.reset();
    if (_animation_object) {
        _animation_object->ResetContext();
    }
}

// ********************************************************************************
// File browser info

bool Session::FillExtendedFileInfo(std::map<std::string, CARTA::FileInfoExtended>& hdu_info_map, CARTA::FileInfo& file_info,
    const std::string& folder, const std::string& filename, const std::string& hdu, bool support_aips_beam, std::string& message) {
    // Fill CARTA::FileInfo and CARTA::FileInfoExtended
    // Map all hdus if no hdu_name supplied and FITS image
    bool file_info_ok(false);

    try {
        // FileInfo
        std::string fullname;
        if (!FillFileInfo(file_info, folder, filename, fullname, message)) {
            return file_info_ok;
        }

        // FileInfoExtended
        auto loader = _loaders.Get(fullname);
        if (!loader) {
            message = "Unsupported format.";
            return file_info_ok;
        }
        loader->SetAipsBeamSupport(support_aips_beam);
        FileExtInfoLoader ext_info_loader(loader);

        std::string requested_hdu(hdu);
        if (requested_hdu.empty() && (file_info.hdu_list_size() > 0)) {
            // Use first hdu
            requested_hdu = file_info.hdu_list(0);
        }

        if (!requested_hdu.empty() || (file_info.type() != CARTA::FileType::FITS)) {
            // Get extended file info for requested hdu or images without hdus
            CARTA::FileInfoExtended file_info_ext;
            file_info_ok = ext_info_loader.FillFileExtInfo(file_info_ext, fullname, requested_hdu, message);
            if (file_info_ok) {
                hdu_info_map[requested_hdu] = file_info_ext;
            }
        } else {
            // Get extended file info for all FITS hdus
            file_info_ok = ext_info_loader.FillFitsFileInfoMap(hdu_info_map, fullname, message);
        }

        if (file_info_ok && loader->IsHistoryBeam()) {
            std::vector<CARTA::Beam> beams;
            std::string error;
            loader->GetBeams(beams, error);
            if (!beams.empty()) {
                auto log_message = fmt::format("Deriving {} beam info from HISTORY headers: BMAJ={:.4f}\" BMIN={:.4f}\" BPA={} deg",
                    filename, beams[0].major_axis(), beams[0].minor_axis(), beams[0].pa());
                spdlog::info(log_message);
                SendLogEvent(log_message, {"file info"}, CARTA::ErrorSeverity::INFO);
            }
        }
    } catch (casacore::AipsError& err) {
        message = err.getMesg();
    }

    return file_info_ok;
}

bool Session::FillExtendedFileInfo(CARTA::FileInfoExtended& extended_info, CARTA::FileInfo& file_info, const std::string& folder,
    const std::string& filename, std::string& hdu, bool support_aips_beam, std::string& message, std::string& fullname) {
    // Fill FileInfoExtended for given file and hdu_name (may include extension name)
    bool file_info_ok(false);

    try {
        // FileInfo
        if (!FillFileInfo(file_info, folder, filename, fullname, message)) {
            return file_info_ok;
        }

        // Get file extended info loader
        auto loader = _loaders.Get(fullname);
        if (!loader) {
            message = "Unsupported format.";
            return file_info_ok;
        }
        loader->SetAipsBeamSupport(support_aips_beam);
        FileExtInfoLoader ext_info_loader = FileExtInfoLoader(loader);

        // Discern hdu for extended file info
        if (hdu.empty()) {
            if (file_info.hdu_list_size() > 0) {
                hdu = file_info.hdu_list(0);
            }

            if (hdu.empty() && (file_info.type() == CARTA::FileType::FITS)) {
                // File info adds empty string for FITS
                if (IsCompressedFits(fullname)) {
                    CompressedFits cfits(fullname);
                    if (!cfits.GetFirstImageHdu(hdu)) {
                        message = "No image HDU found for FITS.";
                        return file_info_ok;
                    }
                } else {
                    std::vector<std::string> hdu_list;
                    FitsHduList fits_hdu_list(fullname);
                    fits_hdu_list.GetHduList(hdu_list, message);

                    if (hdu_list.empty()) {
                        message = "No image HDU found for FITS.";
                        return file_info_ok;
                    }

                    hdu = hdu_list[0].substr(0, hdu_list[0].find(":"));
                }
            }
        }

        file_info_ok = ext_info_loader.FillFileExtInfo(extended_info, fullname, hdu, message);

        if (file_info_ok && loader->IsHistoryBeam()) {
            std::vector<CARTA::Beam> beams;
            std::string error;
            loader->GetBeams(beams, error);
            if (!beams.empty()) {
                auto log_message = fmt::format("Deriving {} beam info from HISTORY headers: BMAJ={:.4f}\" BMIN={:.4f}\" BPA={} deg",
                    filename, beams[0].major_axis(), beams[0].minor_axis(), beams[0].pa());
                spdlog::info(log_message);
                SendLogEvent(log_message, {"file info"}, CARTA::ErrorSeverity::INFO);
            }
        }
    } catch (casacore::AipsError& err) {
        message = err.getMesg();
    }

    return file_info_ok;
}

bool Session::FillExtendedFileInfo(CARTA::FileInfoExtended& extended_info, std::shared_ptr<casacore::ImageInterface<float>> image,
    const std::string& filename, std::string& message, std::shared_ptr<FileLoader>& image_loader) {
    // Fill FileInfoExtended for given image; no hdu
    bool file_info_ok(false);

    try {
        image_loader = FileLoader::GetLoader(image, filename);
        FileExtInfoLoader ext_info_loader(image_loader);
        file_info_ok = ext_info_loader.FillFileExtInfo(extended_info, filename, "", message);
    } catch (casacore::AipsError& err) {
        message = err.getMesg();
    }

    return file_info_ok;
}

bool Session::FillFileInfo(
    CARTA::FileInfo& file_info, const std::string& folder, const std::string& filename, std::string& fullname, std::string& message) {
    // Resolve filename and fill file info submessage
    bool file_info_ok(false);

    fullname = GetResolvedFilename(_top_level_folder, folder, filename, message);
    if (fullname.empty()) {
        return file_info_ok;
    }

    file_info.set_name(filename);
    FileInfoLoader info_loader = FileInfoLoader(fullname);
    file_info_ok = info_loader.FillFileInfo(file_info);

    if (!file_info_ok) {
        message = fmt::format("File info for {} failed.", filename);
    }

    return file_info_ok;
}

// *********************************************************************************
// CARTA ICD implementation

void Session::OnRegisterViewer(const CARTA::RegisterViewer& message, uint16_t icd_version, uint32_t request_id) {
    auto session_id = message.session_id();
    bool success(true);
    std::string status;
    CARTA::SessionType type(CARTA::SessionType::NEW);

    if (icd_version != ICD_VERSION) {
        status = fmt::format("Invalid ICD version number. Expected {}, got {}", ICD_VERSION, icd_version);
        success = false;
    } else if (!session_id) {
        session_id = _id;
        status = fmt::format("Start a new frontend and assign it with session id {}", session_id);
    } else {
        type = CARTA::SessionType::RESUMED;
        if (session_id != _id) {
            spdlog::info("({}) Session setting id to {} (was {}) on resume", fmt::ptr(this), session_id, _id);
            _id = session_id;
            spdlog::info("({}) Session setting id to {}", fmt::ptr(this), session_id);
            status = fmt::format("Start a new backend and assign it with session id {}", session_id);
        } else {
            status = fmt::format("Network reconnected with session id {}", session_id);
        }
    }

    // response
    auto ack_message = Message::RegisterViewerAck(session_id, success, status, type);
    auto& platform_string_map = *ack_message.mutable_platform_strings();
    platform_string_map["release_info"] = GetReleaseInformation();

#ifdef DEPLOYMENT_TYPE
    platform_string_map["deployment"] = DEPLOYMENT_TYPE;
#else
    platform_string_map["deployment"] = "unknown";
#endif

    if (_controller_deployment) {
        platform_string_map["controller_deployment"] = "true";
    }

    if (std::getenv("CARTA_DOCKER_DEPLOYMENT")) {
        platform_string_map["docker_deployment"] = "true";
    }

    std::string arch = OutputOfCommand("uname -m");
    platform_string_map["architecture"] = arch;

#if __APPLE__
    platform_string_map["platform"] = "macOS";
#else
    platform_string_map["platform"] = "Linux";
#endif

    uint32_t feature_flags;
    if (_read_only_mode) {
        feature_flags = CARTA::ServerFeatureFlags::READ_ONLY;
    } else {
        feature_flags = CARTA::ServerFeatureFlags::SERVER_FEATURE_NONE;
    }
    if (_enable_scripting) {
        feature_flags |= CARTA::ServerFeatureFlags::SCRIPTING;
    }
    ack_message.set_server_feature_flags(feature_flags);
    SendEvent(CARTA::EventType::REGISTER_VIEWER_ACK, request_id, ack_message);
}

void Session::OnFileListRequest(const CARTA::FileListRequest& request, uint32_t request_id) {
    auto progress_callback = [&](CARTA::ListProgress progress) { SendEvent(CARTA::EventType::FILE_LIST_PROGRESS, request_id, progress); };
    _file_list_handler->SetProgressCallback(progress_callback);
    CARTA::FileListResponse response;
    FileListHandler::ResultMsg result_msg;
    _file_list_handler->OnFileListRequest(request, response, result_msg);
    if (!response.cancel()) {
        SendEvent(CARTA::EventType::FILE_LIST_RESPONSE, request_id, response);
    }
    if (!result_msg.message.empty()) {
        SendLogEvent(result_msg.message, result_msg.tags, result_msg.severity);
    }
}

void Session::OnFileInfoRequest(const CARTA::FileInfoRequest& request, uint32_t request_id) {
    CARTA::FileInfoResponse response;
    auto& file_info = *response.mutable_file_info();
    std::map<std::string, CARTA::FileInfoExtended> extended_info_map;
    string message;
    bool success = FillExtendedFileInfo(
        extended_info_map, file_info, request.directory(), request.file(), request.hdu(), request.support_aips_beam(), message);

    if (success) {
        // add extended info map to message
        *response.mutable_file_info_extended() = {extended_info_map.begin(), extended_info_map.end()};
    } else {
        // log error
        spdlog::error(message);
    }

    // complete response message
    response.set_success(success);
    response.set_message(message);
    SendEvent(CARTA::EventType::FILE_INFO_RESPONSE, request_id, response);
}

void Session::OnRegionListRequest(const CARTA::RegionListRequest& request, uint32_t request_id) {
    auto progress_callback = [&](CARTA::ListProgress progress) { SendEvent(CARTA::EventType::FILE_LIST_PROGRESS, request_id, progress); };
    _file_list_handler->SetProgressCallback(progress_callback);
    CARTA::RegionListResponse response;
    FileListHandler::ResultMsg result_msg;
    _file_list_handler->OnRegionListRequest(request, response, result_msg);
    if (!response.cancel()) {
        SendEvent(CARTA::EventType::REGION_LIST_RESPONSE, request_id, response);
    }
    if (!result_msg.message.empty()) {
        SendLogEvent(result_msg.message, result_msg.tags, result_msg.severity);
    }
}

void Session::OnRegionFileInfoRequest(const CARTA::RegionFileInfoRequest& request, uint32_t request_id) {
    CARTA::RegionFileInfoResponse response;
    FileListHandler::ResultMsg result_msg;
    _file_list_handler->OnRegionFileInfoRequest(request, response, result_msg);
    SendEvent(CARTA::EventType::REGION_FILE_INFO_RESPONSE, request_id, response);
    if (!result_msg.message.empty()) {
        SendLogEvent(result_msg.message, result_msg.tags, result_msg.severity);
    }
}

bool Session::OnOpenFile(const CARTA::OpenFile& message, uint32_t request_id, bool silent) {
    // Create Frame and send response message
    const auto& directory(message.directory());
    const auto& filename(message.file());
    std::string hdu(message.hdu());
    auto file_id(message.file_id());
    bool lel_expr(message.lel_expr());
    bool support_aips_beam(message.support_aips_beam());

    // response message:
    CARTA::OpenFileAck ack;
    bool success(false);
    string err_message;

    if (lel_expr) {
        // filename field is LEL expression
        // Names in the expression are checked from the directory as the client gave it, not from where its symlinks lead
        std::string dir_path;
        if (!GetResolvedFilename(_top_level_folder, directory, "", err_message, &dir_path).empty()) {
            auto loader = _loaders.Get(filename, dir_path);
            try {
                loader->OpenFile(hdu);
                auto image = loader->GetImage();
                success = OnOpenFile(file_id, filename, image, &ack);
            } catch (const casacore::AipsError& err) {
                _loaders.Remove(filename, dir_path);
                err_message = err.getMesg();
            }
        }
    } else {
        ack.set_file_id(file_id);
        std::string fullname;

        // Set _loader and get file info
        CARTA::FileInfo file_info;
        CARTA::FileInfoExtended file_info_extended;
        bool info_loaded =
            FillExtendedFileInfo(file_info_extended, file_info, directory, filename, hdu, support_aips_beam, err_message, fullname);

        if (info_loaded) {
            // Get or create loader for frame
            auto loader = _loaders.Get(fullname);

            // Open complex image with LEL amplitude instead
            if (loader->IsComplexDataType()) {
                _loaders.Remove(fullname);

                std::string expression = "AMPLITUDE(" + filename + ")";
                bool is_lel_expr(true);
                auto open_file_message =
                    Message::OpenFile(directory, expression, is_lel_expr, hdu, file_id, support_aips_beam, message.render_mode());
                return OnOpenFile(open_file_message, request_id, silent);
            }

            loader->SetAipsBeamSupport(support_aips_beam);

            // create Frame for image
            auto frame = std::shared_ptr<Frame>(new Frame(_id, loader, hdu));

            // query loader for mipmap dataset
            bool has_mipmaps(loader->HasMip(2));

            // remove loader from the cache (if we open another copy of this file, we will need a new loader object)
            _loaders.Remove(fullname);

            if (!frame->IsValid()) {
                err_message = frame->GetErrorMessage();
            } else if (AddFrame(file_id, std::move(frame), false, err_message)) {
                // copy file info, extended file info
                auto response_file_info = Message::FileInfo(file_info.name(), file_info.type(), file_info.size(), hdu);
                *ack.mutable_file_info() = response_file_info;
                *ack.mutable_file_info_extended() = file_info_extended;
                uint32_t feature_flags = CARTA::FileFeatureFlags::FILE_FEATURE_NONE;

                // TODO: Determine these dynamically. For now, this is hard-coded for all HDF5 features.
                if (file_info.type() == CARTA::FileType::HDF5) {
                    feature_flags |= CARTA::FileFeatureFlags::ROTATED_DATASET;
                    feature_flags |= CARTA::FileFeatureFlags::CUBE_HISTOGRAMS;
                    feature_flags |= CARTA::FileFeatureFlags::CHANNEL_HISTOGRAMS;
                    if (has_mipmaps) {
                        feature_flags |= CARTA::FileFeatureFlags::MIP_DATASET;
                    }
                }

                ack.set_file_feature_flags(feature_flags);
                std::vector<CARTA::Beam> beams;
                if (_frames.at(file_id)->GetBeams(beams)) {
                    *ack.mutable_beam_table() = {beams.begin(), beams.end()};
                }
                success = true;
            }
        }
    }

    if (!silent) {
        ack.set_success(success);
        ack.set_message(err_message);
        SendEvent(CARTA::EventType::OPEN_FILE_ACK, request_id, ack);
    }

    if (success) {
        // send histogram with default requirements
        bool channel_changed(true);
        if (!SendRegionHistogramData(file_id, IMAGE_REGION_ID, channel_changed)) {
            err_message = fmt::format("Image histogram for file id {} failed", file_id);
            SendLogEvent(err_message, {"open_file"}, CARTA::ErrorSeverity::ERROR);
        }
    } else if (!err_message.empty()) {
        spdlog::error(err_message);
    }
    return success;
}

bool Session::OnOpenFile(int file_id, const string& name, std::shared_ptr<casacore::ImageInterface<casacore::Float>> image,
    CARTA::OpenFileAck* open_file_ack, bool is_generated) {
    // Response message for opening a file
    open_file_ack->set_file_id(file_id);

    CARTA::FileInfoExtended file_info_extended;
    string err_message;
    std::shared_ptr<FileLoader> image_loader;
    bool info_loaded = FillExtendedFileInfo(file_info_extended, image, name, err_message, image_loader);

    bool success(false);

    if (info_loaded) {
        // Create Frame for image
        auto frame = std::make_unique<Frame>(_id, image_loader, "");

        if (!frame->IsValid()) {
            err_message = frame->GetErrorMessage();
        } else if (AddFrame(file_id, std::move(frame), is_generated, err_message)) {
            // Set file info, extended file info
            auto response_file_info = Message::FileInfo(name, CARTA::FileType::CASA);
            *open_file_ack->mutable_file_info() = response_file_info;
            *open_file_ack->mutable_file_info_extended() = file_info_extended;
            uint32_t feature_flags = CARTA::FileFeatureFlags::FILE_FEATURE_NONE;
            open_file_ack->set_file_feature_flags(feature_flags);
            std::vector<CARTA::Beam> beams;
            if (_frames.at(file_id)->GetBeams(beams)) {
                *open_file_ack->mutable_beam_table() = {beams.begin(), beams.end()};
            }
            success = true;
        }
    }

    open_file_ack->set_success(success);
    open_file_ack->set_message(err_message);

    if (success) {
        bool changed(true); // channel and stokes
        UpdateRegionData(file_id, IMAGE_REGION_ID, changed, changed);
    } else if (!err_message.empty()) {
        spdlog::error(err_message);
    }
    return success;
}

void Session::OnCloseFile(const CARTA::CloseFile& message) {
    auto file_id = message.file_id();
    CheckCancelAnimationOnFileClose(file_id);
    _cursor_settings.ClearSettings(file_id);
    DeleteFrame(file_id);
}

bool Session::AddFrame(int file_id, std::shared_ptr<Frame> frame, bool is_generated, std::string& message) {
    std::unique_lock<std::mutex> lock(_frame_mutex); // open/close lock
    if (!is_generated && _reserved_file_ids.count(file_id)) {
        message = fmt::format("File id {} is reserved for a generated image", file_id);
        return false;
    }
    if (_frames.count(file_id)) {
        DeleteLockedFrame(file_id);
    }
    _frames[file_id] = std::move(frame);
    _last_file_id = std::max(_last_file_id, file_id);
    return true;
}

void Session::DeleteFrame(int file_id) {
    std::unique_lock<std::mutex> lock(_frame_mutex);
    DeleteLockedFrame(file_id);
}

void Session::DeleteLockedFrame(int file_id) {
    // call destructor and erase from map
    if (file_id == ALL_FILES) {
        for (auto& frame : _frames) {
            frame.second->WaitForTaskCancellation(); // call to stop Frame's jobs and wait for jobs finished
            frame.second.reset();                    // delete Frame
        }
        _frames.clear();
        _image_channel_mutexes.clear();
        _image_channel_task_active.clear();
    } else if (_frames.count(file_id)) {
        _frames[file_id]->WaitForTaskCancellation(); // call to stop Frame's jobs and wait for jobs finished
        _frames[file_id].reset();
        _frames.erase(file_id);
        _image_channel_mutexes.erase(file_id);
        _image_channel_task_active.erase(file_id);
    }
    if (_region_handler) {
        _region_handler->RemoveFrame(file_id);
    }
    if (_channel_map_settings) {
        _channel_map_settings->RemoveFile(file_id);
    }
}

void Session::OnAddRequiredTiles(const CARTA::AddRequiredTiles& message, int z, int animation_id, bool skip_data) {
    auto file_id = message.file_id();

    if (!_frames.count(file_id)) {
        return;
    }

    if (skip_data) {
        // Update view settings and skip sending data
        _frames.at(file_id)->SetAnimationViewSettings(message);
        return;
    }

    if (message.tiles().empty()) {
        return;
    }

    if (animation_id > 0 && _animation_object->_stop_called) {
        return;
    }

    int requested_z(z);
    bool is_current_z(z == CURRENT_Z);
    if (is_current_z) {
        requested_z = _frames.at(file_id)->CurrentZ();
    }
    auto stokes = _frames.at(file_id)->CurrentStokes();
    auto sync_id = ++_sync_id;

    int num_tiles = message.tiles_size();
    auto start_message = Message::RasterTileSync(file_id, requested_z, stokes, sync_id, animation_id, num_tiles, false);
    SendFileEvent(file_id, CARTA::EventType::RASTER_TILE_SYNC, 0, start_message);

    CARTA::CompressionType compression_type = message.compression_type();
    float compression_quality = message.compression_quality();

    Timer t;
    ThreadManager::ApplyThreadLimit();
#pragma omp parallel
    {
        int num_threads = omp_get_num_threads();
        int stride = std::min(num_tiles, std::min(num_threads, MAX_TILING_TASKS));
#pragma omp for
        for (int j = 0; j < stride; j++) {
            for (int i = j; i < num_tiles; i += stride) {
                const auto& encoded_coordinate = message.tiles(i);
                auto tile = Tile::Decode(encoded_coordinate);
                auto raster_tile_data = Message::RasterTileData(file_id, sync_id, animation_id);
                bool tile_error(false);
                if (_frames.count(file_id) && _frames.at(file_id)->FillRasterTileData(raster_tile_data, tile, requested_z, stokes,
                                                  compression_type, compression_quality, is_current_z, tile_error)) {
                    // Only use deflate on outgoing message if the raster image compression type is NONE
                    SendFileEvent(
                        file_id, CARTA::EventType::RASTER_TILE_DATA, 0, raster_tile_data, compression_type == CARTA::CompressionType::NONE);
                } else {
                    if (tile_error) {
                        SendLogEvent(fmt::format("Invalid mip calculation: channel={}, x={}, y={}, layer={}", requested_z, tile.x, tile.y,
                                         tile.layer),
                            {"animation"}, CARTA::ErrorSeverity::WARNING);
                    } else {
                        spdlog::warn(
                            "Discarding stale tile request for channel={}, x={}, y={}, layer={}", requested_z, tile.x, tile.y, tile.layer);
                    }
                }
            }
        }
    }

    // Measure duration for get tile data
    spdlog::performance("Get tile data group in {:.3f} ms", t.Elapsed().ms());

    // Send final message with no tiles to signify end of the tile stream, for synchronisation purposes
    auto final_message = Message::RasterTileSync(file_id, requested_z, stokes, sync_id, animation_id, num_tiles, true);
    SendFileEvent(file_id, CARTA::EventType::RASTER_TILE_SYNC, 0, final_message);
}

void Session::OnSetImageChannels(const CARTA::SetImageChannels& message) {
    auto file_id(message.file_id());
    std::unique_lock<std::mutex> lock(_frame_mutex);
    if (_frames.count(file_id)) {
        auto frame = _frames.at(file_id);

        if (message.has_channel_range()) {
            int start_channel(message.channel_range().min());
            int end_channel(message.channel_range().max());
            int num_channel(frame->Depth());
            auto required_tiles = message.required_tiles();
            bool skipped_channel(false);

            // Use animation limits for flow control
            int max_frame_rate(15), max_channel_gap(max_frame_rate / CARTA::InitialAnimationWaitsPerSecond);
            std::chrono::microseconds channel_interval(int64_t(1.0e6 / max_frame_rate));

            for (int chan = start_channel; chan <= end_channel; ++chan) {
                if (chan >= num_channel) {
                    break;
                }
                if (!IsInChannelMapRange(file_id, chan)) {
                    spdlog::debug("Skip channel {} in range {}-{}, not in current range", chan, start_channel, end_channel);
                    skipped_channel = true;
                    continue;
                }

                if (!HasValidChannelMapTiles(file_id, required_tiles)) {
                    spdlog::debug(
                        "Cancel starting at channel {} in range {}-{}, tiles not in current tiles", chan, start_channel, end_channel);
                    break;
                }

                // Check received channel gap if not start channel, or have not skipped channels causing gap
                if (chan > start_channel && !skipped_channel &&
                    _channel_map_received_channel.find(file_id) != _channel_map_received_channel.end()) {
                    int received_channel = _channel_map_received_channel[file_id];

                    // Flow control for received channel gap
                    while (IsInChannelMapRange(file_id, chan) && chan - received_channel > max_channel_gap) {
                        std::this_thread::sleep_for(channel_interval);
                        received_channel = _channel_map_received_channel[file_id];
                    }

                    // Check valid channel/tiles again
                    if (!IsInChannelMapRange(file_id, chan)) {
                        spdlog::debug("Skip channel {} in range {}-{}, not in current range", chan, start_channel, end_channel);
                        continue;
                    }
                    if (!HasValidChannelMapTiles(file_id, required_tiles)) {
                        spdlog::debug(
                            "Cancel starting at channel {} in range {}-{}, no tiles in current tiles", chan, start_channel, end_channel);
                        break;
                    }
                }

                std::vector<int> valid_tiles;
                if (GetValidChannelMapTiles(file_id, required_tiles, valid_tiles)) {
                    auto interval_start_time = std::chrono::high_resolution_clock::now();
                    auto current_required_tiles = Message::AddRequiredTiles(
                        file_id, required_tiles.compression_type(), required_tiles.compression_quality(), valid_tiles);
                    spdlog::debug("Send channel {} in range {}-{}", chan, start_channel, end_channel);
                    OnAddRequiredTiles(current_required_tiles, chan);
                    skipped_channel = false;

                    if (chan < end_channel) {
                        // Wait until interval elapsed to execute next channel.
                        auto wait_us = std::chrono::duration_cast<std::chrono::microseconds>(
                            interval_start_time + channel_interval - std::chrono::high_resolution_clock::now());
                        std::this_thread::sleep_for(wait_us);
                    }
                } else {
                    spdlog::debug(
                        "Cancel starting at channel {} in range {}-{}, no tiles in current tiles", chan, start_channel, end_channel);
                    break;
                }
            }
        } else {
            // Set new channel and/or stokes
            auto z_target = message.channel();
            auto stokes_target = message.stokes();
            bool z_changed(z_target != frame->CurrentZ());
            bool stokes_changed(stokes_target != frame->CurrentStokes());
            std::string err_message;
            if (frame->SetImageChannels(z_target, stokes_target, err_message)) {
                // Send Contour data if required
                SendContourData(file_id);
                // Send vector field data if required
                SendVectorFieldData(file_id);
                bool send_histogram(true);
                UpdateImageData(file_id, send_histogram, z_changed, stokes_changed);
                UpdateRegionData(file_id, ALL_REGIONS, z_changed, stokes_changed);
            } else {
                if (!err_message.empty()) {
                    SendLogEvent(err_message, {"channels"}, CARTA::ErrorSeverity::ERROR);
                }
            }

            // Send any required tiles if they have been requested
            if (message.has_required_tiles()) {
                OnAddRequiredTiles(message.required_tiles());
            }
        }
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"channels"}, CARTA::ErrorSeverity::DEBUG);
    }
}

void Session::OnSetCursor(const CARTA::SetCursor& message, uint32_t request_id) {
    // Set cursor for image indicated by file_id
    auto file_id(message.file_id());
    if (_frames.count(file_id)) { // reference Frame for Region exists
        if (message.has_spatial_requirements()) {
            auto requirements = message.spatial_requirements();
            std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
                requirements.spatial_profiles().begin(), requirements.spatial_profiles().end()};
            _frames.at(file_id)->SetSpatialRequirements(profiles);
        }
        if (_frames.at(file_id)->SetCursor(message.point().x(), message.point().y())) { // cursor changed
            SendSpatialProfileData(file_id, CURSOR_REGION_ID);
            SendSpectralProfileData(file_id, CURSOR_REGION_ID);
        }
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"cursor"}, CARTA::ErrorSeverity::DEBUG);
    }
}

bool Session::OnSetRegion(const CARTA::SetRegion& message, uint32_t request_id, bool silent) {
    // Create new Region or update existing Region
    auto file_id(message.file_id());
    auto region_id(message.region_id());
    auto region_info(message.region_info());
    auto preview_region(message.preview_region());
    std::string err_message;
    bool success(false);

    if (region_id == NEW_REGION_ID && preview_region) {
        // Only update PV preview with valid region id
        return false;
    }

    // RegionState needed for SetRegion and Send PvPreview
    std::vector<CARTA::Point> points = {region_info.control_points().begin(), region_info.control_points().end()};
    RegionState region_state(file_id, region_info.region_type(), points, region_info.rotation());

    if (_frames.count(file_id)) { // reference Frame for Region exists
        if (!_region_handler) {
            // created on demand only
            _region_handler = std::unique_ptr<RegionHandler>(new RegionHandler());
        }

        auto csys = _frames.at(file_id)->CoordinateSystem();
        success = _region_handler->SetRegion(region_id, region_state, csys);

        if (!success) {
            err_message = fmt::format("Region {} parameters for file {} failed", region_id, file_id);
        }
    } else {
        err_message = fmt::format("Cannot set region, file id {} not found", file_id);
    }

    // SetRegion ack
    if (!silent && !preview_region) {
        auto ack = Message::SetRegionAck(region_id, success, err_message);
        SendEvent(CARTA::EventType::SET_REGION_ACK, request_id, ack);
    }

    if (success) {
        // Move data streams off main thread by queueing tasks
        if (_region_handler->UpdatePvPreviewRegion(region_id, region_state)) {
            // Update pv preview (if region is pv cut for preview)
            OnMessageTask* tsk = new PvPreviewUpdateTask(this, ALL_FILES, region_id, preview_region);
            ThreadManager::QueueTask(tsk);
        }

        if (!preview_region) {
            OnMessageTask* tsk = new RegionDataStreamsTask(this, ALL_FILES, region_id);
            ThreadManager::QueueTask(tsk);
        }
    }

    return success;
}

void Session::OnRemoveRegion(const CARTA::RemoveRegion& message) {
    if (_region_handler) {
        _region_handler->RemoveRegion(message.region_id());
    }
}

void Session::OnImportRegion(const CARTA::ImportRegion& message, uint32_t request_id) {
    auto file_id(message.group_id()); // eventually, import into wcs group
    if (_frames.count(file_id)) {
        CARTA::FileType file_type(message.type());
        std::string directory(message.directory()), filename(message.file());
        std::vector<std::string> contents = {message.contents().begin(), message.contents().end()};

        // check for file or contents set
        bool import_file(!filename.empty()), import_contents(!contents.empty());
        if (!import_file && !import_contents) {
            auto import_ack = Message::ImportRegionAck(false, "Import region failed: cannot import by filename or contents.");
            SendFileEvent(file_id, CARTA::EventType::IMPORT_REGION_ACK, request_id, import_ack);
            return;
        }

        std::string region_file; // name or contents
        if (import_file) {
            // check that file can be opened
            std::string error;
            region_file = GetResolvedFilename(_top_level_folder, directory, filename, error);
            if (region_file.empty()) {
                auto import_ack = Message::ImportRegionAck(false, "Import region failed: " + error);
                SendFileEvent(file_id, CARTA::EventType::IMPORT_REGION_ACK, request_id, import_ack);
                return;
            }
        } else {
            // combine vector into one string
            for (auto& line : contents) {
                region_file.append(line);
            }
        }

        Timer t;
        if (!_region_handler) { // created on demand only
            _region_handler = std::unique_ptr<RegionHandler>(new RegionHandler());
        }

        CARTA::ImportRegionAck import_ack;
        _region_handler->ImportRegion(file_id, _frames.at(file_id), file_type, region_file, import_file, import_ack);
        // Measure duration for get tile data
        spdlog::performance("Import region in {:.3f} ms", t.Elapsed().ms());

        // send any errors to log
        std::string ack_message(import_ack.message());
        if (!ack_message.empty()) {
            CARTA::ErrorSeverity level = (import_ack.success() ? CARTA::ErrorSeverity::WARNING : CARTA::ErrorSeverity::ERROR);
            SendLogEvent(ack_message, {"import"}, level);
        }
        // send ack message
        SendFileEvent(file_id, CARTA::EventType::IMPORT_REGION_ACK, request_id, import_ack);
    } else {
        std::string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"import"}, CARTA::ErrorSeverity::DEBUG);
    }
}

void Session::OnExportRegion(const CARTA::ExportRegion& message, uint32_t request_id) {
    auto file_id(message.file_id());
    if (_frames.count(file_id)) {
        if (!_region_handler) {
            std::string error = fmt::format("No region handler for export");
            SendLogEvent(error, {"export"}, CARTA::ErrorSeverity::ERROR);
            return;
        }

        CARTA::ExportRegionAck export_ack;
        if (_read_only_mode) {
            string error = "Exporting region is not allowed in read-only mode";
            spdlog::error(error);
            SendLogEvent(error, {"Export region"}, CARTA::ErrorSeverity::ERROR);
            export_ack.set_success(false);
            export_ack.set_message(error);
        } else {
            // Export filename (optional, for server-side export)
            std::string directory(message.directory()), filename(message.file());
            std::string abs_filename;
            if (!filename.empty()) {
                // export file is on server, form path with filename
                casacore::Path top_level_path(_top_level_folder);
                top_level_path.append(directory);
                top_level_path.append(filename);
                abs_filename = GetPathInFolder(top_level_path.originalName(), _top_level_folder);
            }

            if (!filename.empty() && abs_filename.empty()) {
                export_ack.set_success(false);
                export_ack.set_message("Export region failed: forbidden path.");
            } else {
                std::map<int, CARTA::RegionStyle> region_styles = {message.region_styles().begin(), message.region_styles().end()};

                _region_handler->ExportRegion(file_id, _frames.at(file_id), message.type(), message.coord_type(), region_styles,
                    abs_filename, message.overwrite(), export_ack);
            }
        }
        SendFileEvent(file_id, CARTA::EventType::EXPORT_REGION_ACK, request_id, export_ack);
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"export"}, CARTA::ErrorSeverity::DEBUG);
    }
}

void Session::OnSetSpatialRequirements(const CARTA::SetSpatialRequirements& message) {
    auto file_id(message.file_id());
    if (_frames.count(file_id)) {
        auto region_id = message.region_id();
        std::vector<CARTA::SetSpatialRequirements_SpatialConfig> profiles = {
            message.spatial_profiles().begin(), message.spatial_profiles().end()};

        if (region_id == CURSOR_REGION_ID) {
            _frames.at(file_id)->SetSpatialRequirements(profiles);
            SendSpatialProfileData(file_id, region_id);
        } else if (_region_handler->SetSpatialRequirements(region_id, file_id, _frames.at(file_id), profiles)) {
            SendSpatialProfileData(file_id, region_id);
        } else {
            string error = fmt::format("Spatial requirements failed for region {}: invalid region id or type", region_id);
            SendLogEvent(error, {"spatial"}, CARTA::ErrorSeverity::ERROR);
        }
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"spatial"}, CARTA::ErrorSeverity::DEBUG);
    }
}

void Session::OnSetHistogramRequirements(const CARTA::SetHistogramRequirements& message, uint32_t request_id) {
    auto file_id(message.file_id());
    auto region_id = message.region_id();
    bool requirements_set(false);

    if (_frames.count(file_id)) {
        // Catch cube histogram cancel here
        if ((region_id == CUBE_REGION_ID) && (message.histograms_size() == 0)) { // cancel!
            _histogram_progress = HISTOGRAM_CANCEL;
            _histogram_context.cancel_group_execution();
            SendLogEvent("Histogram cancelled", {"histogram"}, CARTA::ErrorSeverity::INFO);
            return;
        }

        std::vector<CARTA::HistogramConfig> configs = {message.histograms().begin(), message.histograms().end()};

        if (region_id > CURSOR_REGION_ID) {
            if (!_region_handler) {
                string error = fmt::format("Region {} has not been set", region_id);
                SendLogEvent(error, {"histogram"}, CARTA::ErrorSeverity::ERROR);
                return;
            }
            requirements_set = _region_handler->SetHistogramRequirements(region_id, file_id, _frames.at(file_id), configs);
        } else {
            requirements_set = _frames.at(file_id)->SetHistogramRequirements(region_id, configs);
        }

        if (requirements_set) {
            if ((message.histograms_size() > 0) && !SendRegionHistogramData(file_id, region_id)) {
                std::string error = fmt::format("Histogram calculation for region {} failed", region_id);
                SendLogEvent(error, {"histogram"}, CARTA::ErrorSeverity::WARNING);
            }
        } else {
            std::string error = fmt::format("Histogram requirements not valid for region id {}", region_id);
            SendLogEvent(error, {"histogram"}, CARTA::ErrorSeverity::ERROR);
        }
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"histogram"}, CARTA::ErrorSeverity::DEBUG);
        return;
    }
}

void Session::OnSetSpectralRequirements(const CARTA::SetSpectralRequirements& message) {
    auto file_id(message.file_id());
    auto region_id = message.region_id();
    bool requirements_set(false);

    if (_frames.count(file_id)) {
        if (_frames.at(file_id)->ImageShape().size() < 3) {
            string error = "Spectral profile not valid for 2D image.";
            SendLogEvent(error, {"spectral"}, CARTA::ErrorSeverity::WARNING);
            return;
        }

        std::vector<CARTA::SetSpectralRequirements_SpectralConfig> requirements = {
            message.spectral_profiles().begin(), message.spectral_profiles().end()};

        if (region_id > CURSOR_REGION_ID) {
            if (!_region_handler) {
                string error = fmt::format("Region {} has not been set", region_id);
                SendLogEvent(error, {"spectral"}, CARTA::ErrorSeverity::ERROR);
                return;
            }
            requirements_set = _region_handler->SetSpectralRequirements(region_id, file_id, _frames.at(file_id), requirements);
        } else {
            requirements_set = _frames.at(file_id)->SetSpectralRequirements(region_id, requirements);
        }

        if (requirements_set) {
            // RESPONSE
            OnMessageTask* tsk = new SpectralProfileTask(this, file_id, region_id);
            ThreadManager::QueueTask(tsk);
        } else if (region_id != IMAGE_REGION_ID) { // not sure why frontend sends this
            string error = fmt::format("Spectral requirements not valid for region id {}", region_id);
            SendLogEvent(error, {"spectral"}, CARTA::ErrorSeverity::ERROR);
        }
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"spectral"}, CARTA::ErrorSeverity::DEBUG);
    }
}

void Session::QueueStatsRequirements(const CARTA::SetStatsRequirements& message) {
    std::lock_guard<std::mutex> guard(_stats_queue_mutex);
    _queued_stats_requirements.push_back(message);
    ScheduleStatsTask();
}

void Session::QueueRegionStatsData(int file_id, int region_id) {
    std::lock_guard<std::mutex> guard(_stats_queue_mutex);
    std::pair<int, int> stats_data(file_id, region_id);
    if (std::find(_queued_stats_data.begin(), _queued_stats_data.end(), stats_data) == _queued_stats_data.end()) {
        _queued_stats_data.push_back(stats_data);
    }
    ScheduleStatsTask();
}

void Session::ScheduleStatsTask() {
    if (!_is_stats_task_queued && _connected) {
        _is_stats_task_queued = true;
        ThreadManager::QueueTask(new StatsTask(this));
    }
}

void Session::ExecuteStatsTasks() {
    while (true) {
        std::vector<CARTA::SetStatsRequirements> requirements;
        std::vector<std::pair<int, int>> stats_data;
        {
            std::lock_guard<std::mutex> guard(_stats_queue_mutex);
            if (!_connected || (_queued_stats_requirements.empty() && _queued_stats_data.empty())) {
                _queued_stats_requirements.clear();
                _queued_stats_data.clear();
                _is_stats_task_queued = false;
                return;
            }
            requirements.swap(_queued_stats_requirements);
            stats_data.swap(_queued_stats_data);
        }

        // Apply the requirements in arrival order. Rapid changes for a region cost one calculation, for its latest requirements.
        std::vector<std::pair<int, int>> to_send;
        std::map<std::pair<int, int>, bool> has_requirements; // whether the latest requirements of a region ask for statistics
        for (const auto& message : requirements) {
            std::pair<int, int> ids(message.file_id(), message.region_id());
            if (SetStatsRequirements(message)) {
                has_requirements[ids] = message.stats_configs_size() > 0;
                if (std::find(to_send.begin(), to_send.end(), ids) == to_send.end()) {
                    to_send.push_back(ids);
                }
            }
        }
        for (const auto& ids : stats_data) {
            if (std::find(to_send.begin(), to_send.end(), ids) == to_send.end()) {
                to_send.push_back(ids);
            }
        }

        for (const auto& [file_id, region_id] : to_send) {
            auto requirement = has_requirements.find({file_id, region_id});
            if (requirement != has_requirements.end() && !requirement->second) {
                continue; // statistics no longer required
            }
            if (!SendRegionStatsData(file_id, region_id) && requirement != has_requirements.end()) {
                std::string error = fmt::format("Statistics calculation for region {} failed", region_id);
                SendLogEvent(error, {"stats"}, CARTA::ErrorSeverity::ERROR);
            }
        }
    }
}

bool Session::SetStatsRequirements(const CARTA::SetStatsRequirements& message) {
    auto file_id(message.file_id());
    auto region_id = message.region_id();
    if (!_frames.count(file_id)) {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"stats"}, CARTA::ErrorSeverity::DEBUG);
        return false;
    }

    std::vector<CARTA::SetStatsRequirements_StatsConfig> requirements;
    for (size_t i = 0; i < message.stats_configs_size(); ++i) {
        requirements.push_back(message.stats_configs(i));
    }

    bool requirements_set(false);
    if (region_id > CURSOR_REGION_ID) {
        if (!_region_handler) {
            string error = fmt::format("Region {} has not been set", region_id);
            SendLogEvent(error, {"stats"}, CARTA::ErrorSeverity::ERROR);
            return false;
        }
        requirements_set = _region_handler->SetStatsRequirements(region_id, file_id, _frames.at(file_id), requirements);
    } else {
        requirements_set = _frames.at(file_id)->SetStatsRequirements(region_id, requirements);
    }

    if (!requirements_set) {
        string error = fmt::format("Stats requirements not valid for region id {}", region_id);
        SendLogEvent(error, {"stats"}, CARTA::ErrorSeverity::ERROR);
    }
    return requirements_set;
}

void Session::OnSetContourParameters(const CARTA::SetContourParameters& message, bool silent) {
    int file_id(message.file_id());

    if (_frames.count(file_id)) {
        auto frame = _frames.at(file_id);
        const int num_levels = message.levels_size();

        if (frame->SetContourParameters(message) && num_levels && !silent) {
            if (message.has_channel_range()) {
                int start_channel(message.channel_range().min());
                int end_channel(message.channel_range().max());
                int nchan(frame->Depth());
#pragma omp parallel for
                for (int chan = start_channel; chan <= end_channel; ++chan) {
                    if (chan >= nchan) {
                        continue;
                    }
                    SendContourData(file_id, true, chan);
                }
            } else {
                SendContourData(file_id);
            }
        }
    }
}

void Session::OnResumeSession(const CARTA::ResumeSession& message, uint32_t request_id) {
    bool success(true);
    spdlog::info("Session {} [{}] Resumed.", GetId(), GetAddress());

    // Error messages
    std::string err_message;
    std::string err_file_ids = "Problem loading files: ";
    std::string err_region_ids = "Problem loading regions: ";

    // Stop the streaming spectral profile, cube histogram and animation processes
    WaitForTaskCancellation();

    // Clear the message queue
    _out_msgs.clear();

    // Reconnect the session
    ConnectCalled();

    // Close all images
    auto close_file_msg = Message::CloseFile(-1);
    OnCloseFile(close_file_msg);

    Timer t;
    // Open images
    for (int i = 0; i < message.images_size(); ++i) {
        const CARTA::ImageProperties& image = message.images(i);
        bool file_ok(true);

        if (image.stokes_files_size() > 1) {
            auto concat_stokes_files_msg = Message::ConcatStokesFiles(image.file_id(), image.stokes_files());
            // Open a concatenated stokes file
            if (!OnConcatStokesFiles(concat_stokes_files_msg, request_id)) {
                success = false;
                file_ok = false;
                err_file_ids.append(std::to_string(image.file_id()) + " ");
            }
        } else {
            auto open_file_msg = Message::OpenFile(
                image.directory(), image.file(), image.lel_expr(), image.hdu(), image.file_id(), image.support_aips_beam());

            // Open a file
            if (!OnOpenFile(open_file_msg, request_id, true)) {
                success = false;
                file_ok = false;
                err_file_ids.append(std::to_string(image.file_id()) + " ");
            }
        }

        if (file_ok) {
            // Set image channels
            auto set_image_channels_msg = Message::SetImageChannels(image.file_id(), image.channel(), image.stokes());
            OnSetImageChannels(set_image_channels_msg);

            // Set regions
            for (const auto& region_id_info : image.regions()) {
                // region_id_info is <region_id, CARTA::RegionInfo>
                if (region_id_info.first == 0) {
                    CARTA::Point cursor = region_id_info.second.control_points(0);
                    CARTA::SetCursor set_cursor_msg;
                    *set_cursor_msg.mutable_point() = cursor;
                    OnSetCursor(set_cursor_msg, request_id);
                } else {
                    auto set_region_msg = Message::SetRegion(image.file_id(), region_id_info.first, region_id_info.second);
                    if (!OnSetRegion(set_region_msg, request_id, true)) {
                        success = false;
                        err_region_ids.append(std::to_string(region_id_info.first) + " ");
                    }
                }
            }

            // Set contours
            if (image.contour_settings().levels_size()) {
                OnSetContourParameters(image.contour_settings(), true);
            }

            // Set vector overlay
            if (image.vector_overlay_settings().stokes_intensity() >= 0 || image.vector_overlay_settings().stokes_angle() >= 0) {
                OnSetVectorOverlayParameters(image.vector_overlay_settings(), true);
            }
        }
    }

    // Open Catalog files
    for (int i = 0; i < message.catalog_files_size(); ++i) {
        const CARTA::OpenCatalogFile& open_catalog_file_msg = message.catalog_files(i);
        OnOpenCatalogFile(open_catalog_file_msg, request_id, true);
    }

    // Measure duration for resume
    spdlog::performance("Resume in {:.3f} ms", t.Elapsed().ms());

    // RESPONSE
    CARTA::ResumeSessionAck ack;
    ack.set_success(success);
    if (!success) {
        err_message = err_file_ids + err_region_ids;
        ack.set_message(err_message);
    }
    SendEvent(CARTA::EventType::RESUME_SESSION_ACK, request_id, ack);
}

void Session::OnCatalogFileList(CARTA::CatalogListRequest file_list_request, uint32_t request_id) {
    auto progress_callback = [&](CARTA::ListProgress progress) { SendEvent(CARTA::EventType::FILE_LIST_PROGRESS, request_id, progress); };
    _table_controller->SetProgressCallBack(progress_callback);
    CARTA::CatalogListResponse file_list_response;
    _table_controller->OnFileListRequest(file_list_request, file_list_response);
    if (!file_list_response.cancel()) {
        SendEvent(CARTA::EventType::CATALOG_LIST_RESPONSE, request_id, file_list_response);
    }
}

void Session::OnCatalogFileInfo(CARTA::CatalogFileInfoRequest file_info_request, uint32_t request_id) {
    CARTA::CatalogFileInfoResponse file_info_response;
    _table_controller->OnFileInfoRequest(file_info_request, file_info_response);
    SendEvent(CARTA::EventType::CATALOG_FILE_INFO_RESPONSE, request_id, file_info_response);
}

void Session::OnOpenCatalogFile(CARTA::OpenCatalogFile open_file_request, uint32_t request_id, bool silent) {
    CARTA::OpenCatalogFileAck open_file_response;
    _table_controller->OnOpenFileRequest(open_file_request, open_file_response);
    if (!silent) {
        SendEvent(CARTA::EventType::OPEN_CATALOG_FILE_ACK, request_id, open_file_response);
    }
}

void Session::OnCloseCatalogFile(CARTA::CloseCatalogFile close_file_request) {
    _table_controller->OnCloseFileRequest(close_file_request);
}

void Session::OnCatalogFilter(CARTA::CatalogFilterRequest filter_request, uint32_t request_id) {
    _table_controller->OnFilterRequest(filter_request, [&](const CARTA::CatalogFilterResponse& filter_response) {
        // Send partial or final results
        SendEvent(CARTA::EventType::CATALOG_FILTER_RESPONSE, request_id, filter_response);
    });
}

bool Session::ReserveFileIds(
    const google::protobuf::RepeatedField<int32_t>& requested_ids, int num_images, std::vector<int>& file_ids, std::string& message) {
    if (requested_ids.empty()) {
        return true;
    }

    if (requested_ids.size() != num_images) {
        message = fmt::format("The request has {} file ids for {} generated images", requested_ids.size(), num_images);
        return false;
    }

    std::unordered_set<int> checked_ids;
    std::unique_lock<std::mutex> lock(_frame_mutex);
    for (int file_id : requested_ids) {
        if (file_id < 0 || _frames.count(file_id) || _reserved_file_ids.count(file_id) || !checked_ids.insert(file_id).second) {
            message = fmt::format("File id {} for a generated image is invalid or already used", file_id);
            return false;
        }
    }
    _reserved_file_ids.insert(requested_ids.begin(), requested_ids.end());
    file_ids.assign(requested_ids.begin(), requested_ids.end());
    return true;
}

bool Session::ReserveNextFileIds(int num_images, std::vector<int>& file_ids, std::string& message) {
    if (!file_ids.empty()) {
        return true;
    }

    std::unique_lock<std::mutex> lock(_frame_mutex);
    int last_id(_last_file_id);
    for (int file_id : _reserved_file_ids) {
        last_id = std::max(last_id, file_id);
    }
    if (num_images > std::numeric_limits<int>::max() - std::max(last_id, 0)) {
        message = "There are no unused file ids for the generated images";
        return false;
    }
    for (int i = 1; i <= num_images; ++i) {
        file_ids.push_back(last_id + i);
        _reserved_file_ids.insert(last_id + i);
    }
    return true;
}

void Session::ReleaseFileIds(const std::vector<int>& file_ids) {
    std::unique_lock<std::mutex> lock(_frame_mutex);
    for (int file_id : file_ids) {
        _reserved_file_ids.erase(file_id);
    }
}

void Session::OnMomentRequest(const CARTA::MomentRequest& moment_request, uint32_t request_id) {
    int file_id(moment_request.file_id());
    int region_id(moment_request.region_id());

    if (_frames.count(file_id)) {
        auto& frame = _frames.at(file_id);
        // Set moment progress callback function
        auto progress_callback = [&](float progress) {
            auto moment_progress = Message::MomentProgress(file_id, progress);
            SendEvent(CARTA::EventType::MOMENT_PROGRESS, request_id, moment_progress);
        };

        // Do calculations
        std::vector<GeneratedImage> collapse_results;
        CARTA::MomentResponse moment_response;
        std::vector<int> output_file_ids;
        std::string message;
        if (!ReserveFileIds(moment_request.output_file_ids(), moment_request.moments_size(), output_file_ids, message)) {
            moment_response.set_message(message);
        } else if (region_id > 0) {
            _region_handler->CalculateMoments(
                file_id, region_id, frame, progress_callback, moment_request, moment_response, collapse_results);
        } else {
            StokesRegion stokes_region;
            int z_min(moment_request.spectral_range().min());
            int z_max(moment_request.spectral_range().max());

            if (frame->GetImageRegion(file_id, AxisRange(z_min, z_max), moment_request.stokes(), stokes_region)) {
                frame->CalculateMoments(file_id, progress_callback, stokes_region, moment_request, moment_response, collapse_results);
            } else {
                moment_response.set_message(
                    fmt::format("Channels {}-{} or Stokes {} are invalid in image", z_min, z_max, moment_request.stokes()));
            }
        }

        if (!ReserveNextFileIds(collapse_results.size(), output_file_ids, message)) {
            moment_response.set_success(false);
            moment_response.set_message(message);
            collapse_results.clear();
        }

        // Open moments images from the cache, open files acknowledgements will be sent to the frontend
        // MomentGenerator can leave out the median coordinate. The other images keep the ids of their moments.
        bool has_left_out_moment(collapse_results.size() < output_file_ids.size());
        int id_index(0);
        for (auto& collapse_result : collapse_results) {
            if (has_left_out_moment && moment_request.moments(id_index) == CARTA::Moment::MEDIAN_COORDINATE) {
                has_left_out_moment = false;
                ++id_index;
            }
            auto* open_file_ack = moment_response.add_open_file_acks();
            OnOpenFile(output_file_ids[id_index++], collapse_result.name, collapse_result.image, open_file_ack, true);
        }
        ReleaseFileIds(output_file_ids);

        // Send moment response message
        SendEvent(CARTA::EventType::MOMENT_RESPONSE, request_id, moment_response);
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"Moments"}, CARTA::ErrorSeverity::DEBUG);
    }
}

void Session::OnStopMomentCalc(const CARTA::StopMomentCalc& stop_moment_calc) {
    int file_id(stop_moment_calc.file_id());
    if (_frames.count(file_id)) {
        _frames.at(file_id)->StopMomentCalc();
    }
}

void Session::OnSaveFile(const CARTA::SaveFile& save_file, uint32_t request_id) {
    int file_id(save_file.file_id());
    int region_id(save_file.region_id());

    if (_frames.count(file_id)) {
        CARTA::SaveFileAck save_file_ack;
        auto active_frame = _frames.at(file_id);

        if (_read_only_mode) {
            string error = "Saving files is not allowed in read-only mode";
            spdlog::error(error);
            SendLogEvent(error, {"Saving a file"}, CARTA::ErrorSeverity::ERROR);
            save_file_ack.set_success(false);
            save_file_ack.set_message(error);
        } else if (region_id) {
            std::shared_ptr<Region> _region = _region_handler->GetRegion(region_id);
            if (_region) {
                active_frame->SaveFile(_top_level_folder, save_file, save_file_ack, _region);
            } else {
                save_file_ack.set_success(false);
                save_file_ack.set_message("No region with id {} found.", region_id);
            }
        } else {
            // Save full image
            _frames.at(file_id)->SaveFile(_top_level_folder, save_file, save_file_ack, nullptr);
        }

        // Send response message
        SendEvent(CARTA::EventType::SAVE_FILE_ACK, request_id, save_file_ack);
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"Saving a file"}, CARTA::ErrorSeverity::DEBUG);
    }
}

bool Session::OnConcatStokesFiles(const CARTA::ConcatStokesFiles& message, uint32_t request_id) {
    bool success(false);
    if (!_stokes_files_connector) {
        _stokes_files_connector = std::make_unique<StokesFilesConnector>(_top_level_folder);
    }

    CARTA::ConcatStokesFilesAck response;
    std::shared_ptr<casacore::ImageConcat<float>> concatenated_image;
    string concatenated_name;

    if (_stokes_files_connector->DoConcat(message, response, concatenated_image, concatenated_name)) {
        auto* open_file_ack = response.mutable_open_file_ack();
        if (OnOpenFile(message.file_id(), concatenated_name, concatenated_image, open_file_ack)) {
            success = true;
        } else {
            spdlog::error("Fail to open the concatenated stokes image!");
        }
    } else {
        spdlog::error("Fail to concatenate stokes files!");
    }

    // Clear loaders to free images
    _stokes_files_connector->ClearCache();

    SendEvent(CARTA::EventType::CONCAT_STOKES_FILES_ACK, request_id, response);
    return success;
}

void Session::OnPvRequest(const CARTA::PvRequest& pv_request, uint32_t request_id) {
    int file_id(pv_request.file_id());
    int region_id(pv_request.region_id());
    CARTA::PvResponse pv_response;

    if (_frames.count(file_id)) {
        std::vector<int> output_file_ids;
        std::string message;
        if (!_region_handler || (region_id <= CURSOR_REGION_ID)) {
            pv_response.set_success(false);
            pv_response.set_message("Invalid region id.");
        } else if (!pv_request.has_preview_settings() && !ReserveFileIds(pv_request.output_file_ids(), 1, output_file_ids, message)) {
            pv_response.set_success(false);
            pv_response.set_message(message);
        } else {
            Timer t;
            bool is_preview(pv_request.has_preview_settings());
            auto& frame = _frames.at(file_id);
            GeneratedImage pv_image;

            if (is_preview) {
                // Set pv progress callback function
                auto preview_id = pv_request.preview_settings().preview_id();
                auto progress_callback = [&](float progress) {
                    auto pv_progress = Message::PvProgress(file_id, progress, preview_id);
                    SendEvent(CARTA::EventType::PV_PROGRESS, request_id, pv_progress);
                };

                if (_region_handler->CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image)) {
                    // Get image headers for preview image
                    CARTA::FileInfoExtended file_info_extended;
                    auto preview_image = pv_image.image;

                    string err_message;
                    std::shared_ptr<FileLoader> image_loader;
                    if (FillExtendedFileInfo(file_info_extended, preview_image, pv_image.name, err_message, image_loader)) {
                        // Fill response PvPreviewData submessage file info
                        auto* data_message = pv_response.mutable_preview_data();
                        *data_message->mutable_image_info() = file_info_extended;
                    } else {
                        pv_response.set_success(false);
                        pv_response.set_message("Failed to load PV preview image headers.");
                    }
                }
            } else {
                // Set pv progress callback function
                auto progress_callback = [&](float progress) {
                    auto pv_progress = Message::PvProgress(file_id, progress);
                    SendEvent(CARTA::EventType::PV_PROGRESS, request_id, pv_progress);
                };

                if (_region_handler->CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image)) {
                    if (ReserveNextFileIds(1, output_file_ids, message)) {
                        // Fill response OpenFileAck
                        auto* open_file_ack = pv_response.mutable_open_file_ack();
                        OnOpenFile(output_file_ids[0], pv_image.name, pv_image.image, open_file_ack, true);
                    } else {
                        pv_response.set_success(false);
                        pv_response.set_message(message);
                    }
                }
                ReleaseFileIds(output_file_ids);
            }
            spdlog::performance("Generate pv response in {:.3f} ms", t.Elapsed().ms());
        }

        SendEvent(CARTA::EventType::PV_RESPONSE, request_id, pv_response);
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"PV"}, CARTA::ErrorSeverity::DEBUG);
    }
}

void Session::OnStopPvCalc(const CARTA::StopPvCalc& stop_pv_calc) {
    int file_id(stop_pv_calc.file_id());
    if (_region_handler) {
        _region_handler->StopPvCalc(file_id);
    }
}

void Session::OnStopPvPreview(const CARTA::StopPvPreview& stop_pv_preview) {
    int preview_id(stop_pv_preview.preview_id());
    if (_region_handler) {
        _region_handler->StopPvPreview(preview_id);
    }
}

void Session::OnClosePvPreview(const CARTA::ClosePvPreview& close_pv_preview) {
    int preview_id(close_pv_preview.preview_id());
    if (_region_handler) {
        _region_handler->ClosePvPreview(preview_id);
    }
}

void Session::OnFittingRequest(const CARTA::FittingRequest& fitting_request, uint32_t request_id) {
    int file_id(fitting_request.file_id());
    CARTA::FittingResponse fitting_response;

    if (_frames.count(file_id)) {
        Timer t;
        bool success(false);
        int region_id(fitting_request.region_id());
        GeneratedImage model_image;
        GeneratedImage residual_image;

        // Set fitting progress callback function
        auto progress_callback = [&](float progress) {
            auto fitting_progress = Message::FittingProgress(file_id, progress);
            SendEvent(CARTA::EventType::FITTING_PROGRESS, request_id, fitting_progress);
        };

        std::vector<int> output_file_ids;
        int num_images = (fitting_request.create_model_image() ? 1 : 0) + (fitting_request.create_residual_image() ? 1 : 0);
        std::string message;

        if (!ReserveFileIds(fitting_request.output_file_ids(), num_images, output_file_ids, message)) {
            fitting_response.set_message(message);
        } else if (region_id != IMAGE_REGION_ID) {
            if (!_region_handler) {
                _region_handler = std::unique_ptr<RegionHandler>(new RegionHandler());
            }
            success = _region_handler->FitImage(
                fitting_request, fitting_response, _frames.at(file_id), model_image, residual_image, progress_callback);
        } else {
            success = _frames.at(file_id)->FitImage(fitting_request, fitting_response, model_image, residual_image, progress_callback);
        }

        if (success && !ReserveNextFileIds(num_images, output_file_ids, message)) {
            success = false;
            fitting_response.set_success(false);
            fitting_response.set_message(message);
        }

        if (success) {
            int image_index(0);
            if (fitting_request.create_model_image()) {
                auto* model_image_open_file_ack = fitting_response.mutable_model_image();
                OnOpenFile(output_file_ids[image_index++], model_image.name, model_image.image, model_image_open_file_ack, true);
            }
            if (fitting_request.create_residual_image()) {
                auto* residual_image_open_file_ack = fitting_response.mutable_residual_image();
                OnOpenFile(output_file_ids[image_index], residual_image.name, residual_image.image, residual_image_open_file_ack, true);
            }
        }
        ReleaseFileIds(output_file_ids);

        spdlog::performance("Fit 2D image in {:.3f} ms", t.Elapsed().ms());
        SendEvent(CARTA::EventType::FITTING_RESPONSE, request_id, fitting_response);
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"Fitting"}, CARTA::ErrorSeverity::DEBUG);
    }
}

void Session::OnStopFitting(const CARTA::StopFitting& stop_fitting) {
    int file_id(stop_fitting.file_id());
    if (_frames.count(file_id)) {
        _frames.at(file_id)->StopFitting();
    }
}

void Session::OnSetVectorOverlayParameters(const CARTA::SetVectorOverlayParameters& message, bool silent) {
    if (_frames.count(message.file_id()) && _frames.at(message.file_id())->SetVectorOverlayParameters(message) && !silent) {
        SendVectorFieldData(message.file_id());
    }
}

void Session::OnRemoteFileRequest(const CARTA::RemoteFileRequest& message, uint32_t request_id) {
    auto file_id(message.file_id());

    CARTA::RemoteFileResponse response;
    std::string url, err_message;
    bool success = GenerateUrlFromRequest(message, url, err_message);
    if (success) {
        spdlog::info("Fetching remote file from url {}", url);
        auto loader = _loaders.Get(url, "");

        CARTA::OpenFileAck ack;
        try {
            loader->OpenFile("0");

            std::string remote_file_name;
            auto index = ++_remote_file_index;
            if (index > 0) {
                remote_file_name = fmt::format("remote_file{}.fits", index);
            } else {
                remote_file_name = "remote_file.fits";
            }
            spdlog::info("Opening remote file: {}", remote_file_name);

            auto image = loader->GetImage();

            success = OnOpenFile(file_id, remote_file_name, image, response.mutable_open_file_ack());
            if (success) {
                response.set_message("File opened successfully");
            }
        } catch (const casacore::AipsError& err) {
            err_message = err.getMesg();
            response.set_message(err_message);
            success = false;
        }
    } else {
        response.set_message(err_message);
    }
    response.set_success(success);

    SendEvent(CARTA::REMOTE_FILE_RESPONSE, request_id, response);
}

// ******** SEND DATA STREAMS *********

bool Session::CalculateCubeHistogram(int file_id, CARTA::RegionHistogramData& cube_histogram_message) {
    // Calculate cube histogram message fields, and set cache in Frame
    // First try Frame::FillRegionHistogramData to get cached histogram before calculating it here.
    bool calculated(false);
    if (_frames.count(file_id)) {
        try {
            HistogramConfig cube_histogram_config;
            if (!_frames.at(file_id)->GetCubeHistogramConfig(cube_histogram_config)) {
                return calculated; // no requirements
            }

            Timer t;
            auto num_bins = cube_histogram_config.num_bins;

            // Get stokes index
            int stokes;
            if (!_frames.at(file_id)->GetStokesTypeIndex(cube_histogram_config.coordinate, stokes)) {
                return calculated;
            }

            // To send periodic updates
            _histogram_progress = 0.0;
            auto t_start = std::chrono::high_resolution_clock::now();
            int request_id(0);
            size_t depth(_frames.at(file_id)->Depth());
            size_t total_z(depth * 2); // for progress; go through z twice, for stats then histogram

            // stats for entire cube
            BasicStats<float> cube_stats;
            for (size_t z = 0; z < depth; ++z) {
                // stats for this z
                BasicStats<float> z_stats;
                if (!_frames.at(file_id)->GetBasicStats(z, stokes, z_stats)) {
                    return calculated;
                }
                cube_stats.join(z_stats);

                // check for cancel
                if (_histogram_context.is_group_execution_cancelled()) {
                    break;
                }

                // check for progress update
                auto t_end = std::chrono::high_resolution_clock::now();
                auto dt = std::chrono::duration_cast<std::chrono::microseconds>(t_end - t_start).count();
                if ((dt / 1e6) > UPDATE_HISTOGRAM_PROGRESS_PER_SECONDS) {
                    // send progress
                    float this_z(z);
                    _histogram_progress = this_z / total_z;
                    auto progress_msg =
                        Message::RegionHistogramData(file_id, CUBE_REGION_ID, ALL_Z, stokes, _histogram_progress, cube_histogram_config);
                    auto* message_histogram = progress_msg.mutable_histograms();
                    SendFileEvent(file_id, CARTA::EventType::REGION_HISTOGRAM_DATA, request_id, progress_msg);
                    t_start = t_end;
                }
            }

            // Set histogram bounds
            auto bounds = cube_histogram_config.GetBounds(cube_stats);

            // check cancel and proceed
            if (!_histogram_context.is_group_execution_cancelled()) {
                _frames.at(file_id)->CacheCubeStats(stokes, cube_stats);

                // send progress message: half done
                _histogram_progress = 0.50;
                auto half_progress =
                    Message::RegionHistogramData(file_id, CUBE_REGION_ID, ALL_Z, stokes, _histogram_progress, cube_histogram_config);
                auto* message_histogram = half_progress.mutable_histograms();
                SendFileEvent(file_id, CARTA::EventType::REGION_HISTOGRAM_DATA, request_id, half_progress);

                // get histogram bins for each z and accumulate bin counts in cube_bins
                Histogram z_histogram; // histogram for each z using cube stats
                Histogram cube_histogram;
                for (size_t z = 0; z < depth; ++z) {
                    if (!_frames.at(file_id)->CalculateHistogram(CUBE_REGION_ID, z, stokes, num_bins, bounds, z_histogram)) {
                        return calculated; // z histogram failed
                    }

                    if (z == 0) {
                        cube_histogram = std::move(z_histogram);
                    } else {
                        cube_histogram.Add(z_histogram);
                    }

                    // check for cancel
                    if (_histogram_context.is_group_execution_cancelled()) {
                        break;
                    }

                    auto t_end = std::chrono::high_resolution_clock::now();
                    auto dt = std::chrono::duration_cast<std::chrono::microseconds>(t_end - t_start).count();
                    if ((dt / 1e6) > UPDATE_HISTOGRAM_PROGRESS_PER_SECONDS) {
                        // Send progress update
                        float this_z(z);
                        _histogram_progress = 0.5 + (this_z / total_z);
                        auto progress_msg = Message::RegionHistogramData(
                            file_id, CUBE_REGION_ID, ALL_Z, stokes, _histogram_progress, cube_histogram_config);
                        auto* message_histogram = progress_msg.mutable_histograms();
                        FillHistogram(message_histogram, cube_stats, cube_histogram);
                        SendFileEvent(file_id, CARTA::EventType::REGION_HISTOGRAM_DATA, request_id, progress_msg);
                        t_start = t_end;
                    }
                }

                // set completed cube histogram
                if (!_histogram_context.is_group_execution_cancelled()) {
                    cube_histogram_message.set_file_id(file_id);
                    cube_histogram_message.set_region_id(CUBE_REGION_ID);
                    cube_histogram_message.set_channel(ALL_Z);
                    cube_histogram_message.set_stokes(stokes);
                    cube_histogram_message.set_progress(1.0);
                    // fill histogram fields from last z histogram
                    cube_histogram_message.clear_histograms();
                    auto* message_histogram = cube_histogram_message.mutable_histograms();
                    FillHistogram(message_histogram, cube_stats, cube_histogram);

                    // cache cube histogram
                    _frames.at(file_id)->CacheCubeHistogram(stokes, cube_histogram);

                    auto dt = t.Elapsed();
                    spdlog::performance(
                        "Fill cube histogram in {:.3f} ms at {:.3f} MPix/s", dt.ms(), (float)cube_stats.num_pixels / dt.us());

                    calculated = true;
                }
            }
            _histogram_progress = 1.0;
        } catch (std::out_of_range& range_error) {
            _histogram_progress = 1.0;
            string error = fmt::format("File id {} closed", file_id);
            SendLogEvent(error, {"histogram"}, CARTA::ErrorSeverity::DEBUG);
        }
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"histogram"}, CARTA::ErrorSeverity::DEBUG);
    }
    return calculated;
}

bool Session::SendSpatialProfileData(int file_id, int region_id) {
    // return true if data sent
    bool data_sent(false);
    std::vector<CARTA::SpatialProfileData> spatial_profile_messages;

    if (region_id > CURSOR_REGION_ID || region_id == ALL_REGIONS || file_id == ALL_FILES) {
        if (region_id == ALL_REGIONS || region_id == CURSOR_REGION_ID) {
            data_sent = SendSpatialProfileData(file_id, CURSOR_REGION_ID);
        }
        if (_region_handler) {
            data_sent |= _region_handler->FillSpatialProfileData(
                [&](CARTA::SpatialProfileData spatial_profile_message) {
                    if (spatial_profile_message.profiles_size() > 0) {
                        auto spatial_file_id = spatial_profile_message.file_id();
                        SendFileEvent(spatial_file_id, CARTA::EventType::SPATIAL_PROFILE_DATA, 0, spatial_profile_message);
                        data_sent = true;
                    }
                },
                file_id, region_id);
        }
    } else if (region_id == CURSOR_REGION_ID) {
        // Cursor spatial profile
        if (_frames.find(file_id) != _frames.end()) {
            if (_frames.at(file_id)->FillSpatialProfileData(spatial_profile_messages)) {
                for (auto& spatial_profile_message : spatial_profile_messages) {
                    spatial_profile_message.set_file_id(file_id);
                    spatial_profile_message.set_region_id(region_id);
                    SendFileEvent(file_id, CARTA::EventType::SPATIAL_PROFILE_DATA, 0, spatial_profile_message);
                    data_sent = true;
                }
            }
        } else {
            string error = fmt::format("File id {} not found", file_id);
            SendLogEvent(error, {"spatial"}, CARTA::ErrorSeverity::DEBUG);
        }
    } else {
        string error = fmt::format("Spatial profiles not valid for region {} type", region_id);
        SendLogEvent(error, {"spatial"}, CARTA::ErrorSeverity::DEBUG);
    }
    return data_sent;
}

bool Session::SendSpectralProfileData(int file_id, int region_id, bool stokes_changed) {
    // return true if data sent
    bool data_sent(false);
    if (region_id == ALL_REGIONS && !_region_handler) {
        return data_sent;
    }

    if ((region_id > CURSOR_REGION_ID) || (region_id == ALL_REGIONS) || (file_id == ALL_FILES)) {
        // Region spectral profile
        data_sent = _region_handler->FillSpectralProfileData(
            [&](CARTA::SpectralProfileData profile_data) {
                if (profile_data.profiles_size() > 0) {
                    // send (partial) profile data to the frontend for each region/file combo
                    SendFileEvent(profile_data.file_id(), CARTA::EventType::SPECTRAL_PROFILE_DATA, 0, profile_data);
                }
            },
            region_id, file_id, stokes_changed);
    } else if (region_id == CURSOR_REGION_ID) {
        // Cursor spectral profile
        if (_frames.find(file_id) != _frames.end()) {
            data_sent = _frames.at(file_id)->FillSpectralProfileData(
                [&](CARTA::SpectralProfileData profile_data) {
                    if (profile_data.profiles_size() > 0) {
                        profile_data.set_file_id(file_id);
                        profile_data.set_region_id(region_id);
                        // send (partial) profile data to the frontend
                        SendFileEvent(file_id, CARTA::EventType::SPECTRAL_PROFILE_DATA, 0, profile_data);
                    }
                },
                region_id, stokes_changed);
        }
    }
    return data_sent;
}

bool Session::SendRegionHistogramData(int file_id, int region_id, bool channel_changed) {
    // return true if data sent
    bool data_sent(false);
    if (region_id == ALL_REGIONS && !_region_handler) {
        return data_sent;
    }

    auto region_histogram_data_callback = [&](CARTA::RegionHistogramData histogram_data) {
        if (histogram_data.has_histograms()) {
            SendFileEvent(histogram_data.file_id(), CARTA::EventType::REGION_HISTOGRAM_DATA, 0, histogram_data);
            data_sent = true;
        }
    };

    if ((region_id > CURSOR_REGION_ID) || (region_id == ALL_REGIONS) || (file_id == ALL_FILES)) {
        // Region histogram
        data_sent = _region_handler->FillRegionHistogramData(region_histogram_data_callback, region_id, file_id);
    } else if (region_id < CURSOR_REGION_ID) {
        // Image or cube histogram
        if (_frames.count(file_id)) {
            bool filled_by_frame(
                _frames.at(file_id)->FillRegionHistogramData(region_histogram_data_callback, region_id, file_id, channel_changed));

            if (!filled_by_frame && region_id == CUBE_REGION_ID) { // not in cache, calculate cube histogram
                CARTA::RegionHistogramData histogram_data;
                if (CalculateCubeHistogram(file_id, histogram_data)) {
                    SendFileEvent(file_id, CARTA::EventType::REGION_HISTOGRAM_DATA, 0, histogram_data);
                    data_sent = true;
                }
            }
        }
    } else {
        string error = fmt::format("File id {} not found", file_id);
        SendLogEvent(error, {"histogram"}, CARTA::ErrorSeverity::DEBUG);
    }
    return data_sent;
}

bool Session::SendRegionStatsData(int file_id, int region_id) {
    // return true if data sent
    bool data_sent(false);
    if (region_id == ALL_REGIONS && !_region_handler) {
        return data_sent;
    }

    auto region_stats_data_callback = [&](CARTA::RegionStatsData region_stats_data) {
        if (region_stats_data.statistics_size() > 0) {
            SendFileEvent(region_stats_data.file_id(), CARTA::EventType::REGION_STATS_DATA, 0, region_stats_data);
        }
    };

    if ((region_id > CURSOR_REGION_ID) || (region_id == ALL_REGIONS) || (file_id == ALL_FILES)) {
        // Region stats
        data_sent = _region_handler->FillRegionStatsData(region_stats_data_callback, region_id, file_id);
    } else if (region_id == IMAGE_REGION_ID) {
        // Image stats. The stats task runs outside _frame_mutex, so keep the frame and make DeleteFrame() wait
        // until the calculation, which it cancels, has stopped.
        std::shared_ptr<Frame> frame;
        {
            std::lock_guard<std::mutex> lock(_frame_mutex);
            auto it = _frames.find(file_id);
            if (it != _frames.end()) {
                frame = it->second;
            }
        }
        if (frame) {
            std::shared_lock frame_lock(frame->GetActiveTaskMutex());
            if (frame->IsConnected()) {
                data_sent = frame->FillRegionStatsData(region_stats_data_callback, region_id, file_id);
            }
        }
    }
    return data_sent;
}

bool Session::SendPvPreview(int file_id, int region_id, bool preview_region) {
    // return true if data sent
    Timer t;
    auto pv_preview_callback = [&](CARTA::PvResponse& response, GeneratedImage& pv_image) {
        if (response.has_preview_data()) {
            auto data_message = response.mutable_preview_data();
            auto data_compression = data_message->compression_type();
            if (pv_image.image) {
                // Complete data stream message with pv image file info
                CARTA::FileInfoExtended file_info_extended;
                string err_message;
                std::shared_ptr<FileLoader> image_loader;
                if (FillExtendedFileInfo(file_info_extended, pv_image.image, pv_image.name, err_message, image_loader)) {
                    *(data_message->mutable_image_info()) = file_info_extended;
                }
            }

            spdlog::performance("Update pv preview in {:.3f} ms", t.Elapsed().ms());
            // Send PvPreviewData with preview id, even if failed.
            // Only compress message if data is not compressed.
            SendEvent(CARTA::EventType::PV_PREVIEW_DATA, 0, *data_message, data_compression == CARTA::CompressionType::NONE);
        }
    };

    return _region_handler->UpdatePvPreviewImage(file_id, region_id, preview_region, pv_preview_callback);
}

void Session::StopPvPreviewUpdates(int preview_id) {
    if (_region_handler) {
        _region_handler->StopPvPreviewUpdates(preview_id);
    }
}

bool Session::SendContourData(int file_id, bool ignore_empty, int channel) {
    if (_frames.count(file_id)) {
        auto frame = _frames.at(file_id);
        const ContourSettings settings = frame->GetContourParameters();
        int num_levels = settings.levels.size();
        int contour_channel = channel == CURRENT_Z ? frame->CurrentZ() : channel;

        if (!num_levels) {
            if (ignore_empty) {
                return false;
            } else {
                auto empty_response =
                    Message::ContourImageData(file_id, settings.reference_file_id, contour_channel, frame->CurrentStokes(), 1.0);
                SendFileEvent(file_id, CARTA::EventType::CONTOUR_IMAGE_DATA, 0, empty_response);
                return true;
            }
        }

        int64_t total_vertices = 0;

        auto callback = [&](double level, double progress, const std::vector<float>& vertices, const std::vector<int>& indices) {
            // Currently only supports identical reference file IDs
            auto partial_response =
                Message::ContourImageData(file_id, settings.reference_file_id, contour_channel, frame->CurrentStokes(), progress);
            std::vector<char> compression_buffer;
            const float pixel_rounding = std::max(1, std::min(32, settings.decimation));
#if _DISABLE_CONTOUR_COMPRESSION_
            const int compression_level = 0;
#else
            const int compression_level = std::max(0, std::min(20, settings.compression_level));
#endif
            // Fill contour set
            auto contour_set = partial_response.add_contour_sets();
            contour_set->set_level(level);

            const int N = vertices.size();
            total_vertices += N;

            if (N) {
                if (compression_level < 1) {
                    contour_set->set_raw_coordinates(vertices.data(), N * sizeof(float));
                    contour_set->set_uncompressed_coordinates_size(N * sizeof(float));
                    contour_set->set_raw_start_indices(indices.data(), indices.size() * sizeof(int32_t));
                    contour_set->set_decimation_factor(0);
                } else {
                    std::vector<int32_t> vertices_shuffled;
                    RoundAndEncodeVertices(vertices, vertices_shuffled, pixel_rounding);

                    // Compress using Zstd library
                    const size_t src_size = N * sizeof(int32_t);
                    compression_buffer.resize(ZSTD_compressBound(src_size));
                    size_t compressed_size = ZSTD_compress(
                        compression_buffer.data(), compression_buffer.size(), vertices_shuffled.data(), src_size, compression_level);

                    contour_set->set_raw_coordinates(compression_buffer.data(), compressed_size);
                    contour_set->set_raw_start_indices(indices.data(), indices.size() * sizeof(int32_t));
                    contour_set->set_uncompressed_coordinates_size(src_size);
                    contour_set->set_decimation_factor(pixel_rounding);
                }
            }
            // Only use deflate compression if contours don't have ZSTD compression
            SendFileEvent(partial_response.file_id(), CARTA::EventType::CONTOUR_IMAGE_DATA, 0, partial_response, compression_level < 1);
        };

        if (frame->ContourImage(callback, contour_channel)) {
            return true;
        }
        SendLogEvent("Error processing contours", {"contours"}, CARTA::ErrorSeverity::WARNING);
    }
    return false;
}

void Session::UpdateImageData(int file_id, bool send_image_histogram, bool z_changed, bool stokes_changed) {
    // Send updated data for image regions with requirements when z or stokes changes.
    // Do not send image histogram if already sent with raster data.
    if (_frames.count(file_id)) {
        if (stokes_changed) {
            SendSpectralProfileData(file_id, CURSOR_REGION_ID, stokes_changed);
        }

        bool channel_changed(z_changed || stokes_changed);
        if (channel_changed) {
            if (send_image_histogram) {
                SendRegionHistogramData(file_id, IMAGE_REGION_ID, channel_changed);
            }

            QueueRegionStatsData(file_id, IMAGE_REGION_ID);

            if (z_changed) { // requirements sent for stokes change
                SendSpatialProfileData(file_id, ALL_REGIONS);
            }
        }
    }
}

void Session::UpdateRegionData(int file_id, int region_id, bool z_changed, bool stokes_changed) {
    // Send updated data for user-set regions with requirements when z, stokes, or region changes.
    bool image_frame_changed(z_changed || stokes_changed);
    if (stokes_changed || !image_frame_changed) { // stokes or region changed
        SendSpectralProfileData(file_id, region_id, stokes_changed);
    }

    // Send histogram, stats, and spatial profile if z, stokes, or region changes
    SendRegionHistogramData(file_id, region_id, image_frame_changed);
    QueueRegionStatsData(file_id, region_id);
    SendSpatialProfileData(file_id, region_id);
}

void Session::RegionDataStreams(int file_id, int region_id) {
    bool changed(false); // channel and stokes
    if (region_id > CURSOR_REGION_ID) {
        UpdateRegionData(file_id, region_id, changed, changed);
    } else {
        // Not needed, triggered by SET_REGION which does not apply to image, cube, or cursor.
        // Added for completeness to avoid future problems.
        bool send_histogram(false);
        UpdateImageData(file_id, send_histogram, changed, changed);
    }
}

bool Session::SendVectorFieldData(int file_id) {
    if (_frames.count(file_id) && _frames.at(file_id)->IsValid()) {
        // Set callback function
        auto callback = [&](CARTA::VectorOverlayTileData& partial_response) {
            SendFileEvent(file_id, CARTA::EventType::VECTOR_OVERLAY_TILE_DATA, 0, partial_response);
        };

        // Do PI/PA calculations
        if (_frames.at(file_id)->CalculateVectorField(callback)) {
            return true;
        }
        SendLogEvent("Error processing vector field image", {"vector field"}, CARTA::ErrorSeverity::WARNING);
    }
    return false;
}

// *********************************************************************************
// SEND uWEBSOCKET MESSAGES

// Sends an event to the client with a given event name (padded/concatenated to 32 characters) and a given ProtoBuf message
void Session::SendEvent(CARTA::EventType event_type, uint32_t event_id, const google::protobuf::MessageLite& message, bool compress) {
    logger::LogSentEventType(event_type);

    std::vector<char> msg = Message::EncodeMessage(event_type, event_id, message);

    // Skip compression on files smaller than 1 kB
    auto msg_vs_compress = std::make_pair(std::move(msg), compress && msg.size() > 1024);

    _out_msgs.push(msg_vs_compress);

    // uWS::Loop::defer(function) is the only thread-safe function.
    // Use it to defer the calling of a function to the thread that runs the Loop.
    if (_loop && _socket) {
        _loop->defer([&]() {
            std::pair<std::vector<char>, bool> msg;
            if (_connected) {
                while (_out_msgs.try_pop(msg)) {
                    std::string_view sv(msg.first.data(), msg.first.size());
                    _socket->cork([&]() {
                        auto status = _socket->send(sv, uWS::OpCode::BINARY, msg.second);
                        if (status == uWS::WebSocket<false, true, PerSocketData>::DROPPED) {
                            spdlog::error("Failed to send message of size {} kB", sv.size() / 1024.0);
                        } else if (status == uWS::WebSocket<false, true, PerSocketData>::BACKPRESSURE) {
                            spdlog::warn("socket send status=BACKPRESSURE");
                        }
                    });
                }
            }
        });
    }
}

void Session::SendFileEvent(
    int32_t file_id, CARTA::EventType event_type, uint32_t event_id, google::protobuf::MessageLite& message, bool compress) {
    // do not send if file is closed
    if (_frames.count(file_id)) {
        SendEvent(event_type, event_id, message, compress);
    }
}

void Session::SendLogEvent(const std::string& message, std::vector<std::string> tags, CARTA::ErrorSeverity severity) {
    auto error_data = Message::ErrorData(message, tags, severity);
    SendEvent(CARTA::EventType::ERROR_DATA, 0, error_data);
    if ((severity > CARTA::ErrorSeverity::DEBUG)) {
        spdlog::debug("Session {}: {}", _id, message);
    }
}

// *********************************************************************************
// ANIMATION

bool Session::BuildAnimationObject(CARTA::StartAnimation& msg, uint32_t request_id) {
    CARTA::AnimationFrame start_frame, first_frame, last_frame, delta_frame;
    int file_id;
    uint32_t frame_rate;
    bool looping, reverse_at_end, always_wait;

    start_frame = msg.start_frame();
    first_frame = msg.first_frame();
    last_frame = msg.last_frame();
    delta_frame = msg.delta_frame();
    file_id = msg.file_id();
    frame_rate = msg.frame_rate();
    looping = msg.looping();
    reverse_at_end = msg.reverse();
    always_wait = true;
    _animation_id++;
    std::vector<int> stokes_indices;
    if (!msg.stokes_indices().empty()) {
        stokes_indices = {msg.stokes_indices().begin(), msg.stokes_indices().end()};
    }

    if (_frames.count(file_id)) {
        _frames.at(file_id)->SetAnimationViewSettings(msg.required_tiles());
        _animation_object = std::unique_ptr<AnimationObject>(new AnimationObject(file_id, start_frame, first_frame, last_frame, delta_frame,
            msg.matched_frames(), stokes_indices, frame_rate, looping, reverse_at_end, always_wait));
        auto ack_message = Message::StartAnimationAck(true, _animation_id, "Starting animation");
        SendEvent(CARTA::EventType::START_ANIMATION_ACK, request_id, ack_message);
    } else {
        auto ack_message = Message::StartAnimationAck(false, _animation_id, "Incorrect file ID");
        SendEvent(CARTA::EventType::START_ANIMATION_ACK, request_id, ack_message);
        return false;
    }
    return true;
}

void Session::ExecuteAnimationFrameInner(int animation_id) {
    CARTA::AnimationFrame curr_frame;

    curr_frame = _animation_object->_next_frame;
    auto active_file_id(_animation_object->_file_id);
    if (_frames.count(active_file_id)) {
        auto active_frame = _frames.at(active_file_id);

        try {
            std::string err_message;
            auto active_frame_z = curr_frame.channel();
            auto active_frame_stokes = _animation_object->_stokes_indices[curr_frame.stokes()];

            if ((_animation_object->_context).is_group_execution_cancelled()) {
                return;
            }

            if (_animation_object->_stop_called) {
                return;
            }

            bool z_changed(active_frame_z != active_frame->CurrentZ());
            bool stokes_changed(active_frame_stokes != active_frame->CurrentStokes());

            _animation_object->_current_frame = curr_frame;
            auto offset = active_frame_z - _animation_object->_first_frame.channel();

            Timer t;
            if (z_changed && offset >= 0 && !_animation_object->_matched_frames.empty()) {
                std::vector<int32_t> file_ids_to_update;
                // Update z sequentially
                for (auto& entry : _animation_object->_matched_frames) {
                    auto file_id = entry.first;
                    auto& frame_numbers = entry.second;
                    bool is_active_frame = file_id == active_file_id;
                    if (_frames.count(file_id)) {
                        auto& frame = _frames.at(file_id);
                        // Skip out of bounds frames
                        if (!is_active_frame && offset >= frame_numbers.size()) {
                            spdlog::error("Animator: Missing entries in matched frame list for file {}", file_id);
                            continue;
                        }
                        float z_val = is_active_frame ? active_frame_z : frame_numbers[offset];
                        if (std::isfinite(z_val)) {
                            int rounded_z;
                            if (is_active_frame) {
                                rounded_z = active_frame_z;
                            } else {
                                rounded_z = std::round(std::clamp(z_val, 0.0f, (float)(frame->Depth() - 1)));
                            }
                            if (rounded_z != frame->CurrentZ() && frame->SetImageChannels(rounded_z, frame->CurrentStokes(), err_message)) {
                                // Send image histogram and profiles
                                // TODO: do we need to send this?
                                UpdateImageData(file_id, true, z_changed, stokes_changed);
                                file_ids_to_update.push_back(file_id);
                            } else {
                                if (!err_message.empty()) {
                                    SendLogEvent(err_message, {"animation"}, CARTA::ErrorSeverity::ERROR);
                                }
                            }
                        }
                    } else {
                        spdlog::error("Animator: Missing matched frame list for file {}", file_id);
                    }
                }
                // Calculate and send images, contours and profiles
                auto num_files = file_ids_to_update.size();
                for (auto i = 0; i < num_files; i++) {
                    auto file_id = file_ids_to_update[i];
                    bool is_active_frame = file_id == active_file_id;
                    // Send contour data if required. Empty contour data messages are sent if there are no contour levels
                    if (_animation_object->_stop_called) {
                        return;
                    }
                    SendContourData(file_id, is_active_frame);

                    // Send vector field data if required
                    if (_animation_object->_stop_called) {
                        return;
                    }
                    SendVectorFieldData(file_id);

                    // Send tile data
                    if (_animation_object->_stop_called) {
                        return;
                    }
                    OnAddRequiredTiles(_frames.at(file_id)->GetAnimationViewSettings(), CURRENT_Z, animation_id);

                    // Send region histograms and profiles
                    if (_animation_object->_stop_called) {
                        return;
                    }
                    UpdateRegionData(file_id, ALL_REGIONS, z_changed, stokes_changed);
                }
            } else {
                if (active_frame->SetImageChannels(active_frame_z, active_frame_stokes, err_message)) {
                    // Send image histogram and profiles
                    bool send_histogram(true);
                    if (_animation_object->_stop_called) {
                        return;
                    }
                    UpdateImageData(active_file_id, send_histogram, z_changed, stokes_changed);

                    // Send contour data if required
                    if (_animation_object->_stop_called) {
                        return;
                    }
                    SendContourData(active_file_id);

                    // Send vector field data if required
                    if (_animation_object->_stop_called) {
                        return;
                    }
                    SendVectorFieldData(active_file_id);

                    // Send tile data
                    if (_animation_object->_stop_called) {
                        return;
                    }
                    OnAddRequiredTiles(active_frame->GetAnimationViewSettings(), CURRENT_Z, animation_id);

                    // Send region histograms and profiles
                    if (_animation_object->_stop_called) {
                        return;
                    }
                    UpdateRegionData(active_file_id, ALL_REGIONS, z_changed, stokes_changed);
                } else {
                    if (!err_message.empty()) {
                        SendLogEvent(err_message, {"animation"}, CARTA::ErrorSeverity::ERROR);
                    }
                }
            }

            // Measure duration for frame changing as animating
            if (z_changed || stokes_changed) {
                spdlog::performance("Animator: Change frame in {:.3f} ms", t.Elapsed().ms());
            }
        } catch (std::out_of_range& range_error) {
            string error = fmt::format("File id {} closed", active_file_id);
            SendLogEvent(error, {"animation"}, CARTA::ErrorSeverity::DEBUG);
        }
    } else {
        string error = fmt::format("File id {} not found", active_file_id);
        SendLogEvent(error, {"animation"}, CARTA::ErrorSeverity::DEBUG);
    }
}

bool Session::ExecuteAnimationFrame() {
    CARTA::AnimationFrame curr_frame;
    bool recycle_task = true;

    if (!_animation_object->_file_open) {
        return false;
    }

    if (_animation_object->_waiting_flow_event) {
        return false;
    }

    if (_animation_object->_stop_called) {
        return false;
    }

    auto animation_id = _animation_id; // Make sure tile data message has an id

    auto wait_duration_ms = std::chrono::duration_cast<std::chrono::microseconds>(
        _animation_object->_t_last + _animation_object->_frame_interval - std::chrono::high_resolution_clock::now());

    if ((wait_duration_ms.count() < _animation_object->_wait_duration_ms) || _animation_object->_always_wait) {
        // Wait for time to execute next frame processing.
        std::this_thread::sleep_for(wait_duration_ms);

        if (_animation_object->_stop_called) {
            return false;
        }

        curr_frame = _animation_object->_next_frame;
        ExecuteAnimationFrameInner(animation_id);

        CARTA::AnimationFrame tmp_frame;
        CARTA::AnimationFrame delta_frame = _animation_object->_delta_frame;

        if (_animation_object->_going_forward) {
            tmp_frame.set_channel(curr_frame.channel() + delta_frame.channel());
            tmp_frame.set_stokes(curr_frame.stokes() + delta_frame.stokes());

            if ((tmp_frame.channel() > _animation_object->_last_frame.channel()) ||
                (tmp_frame.stokes() > _animation_object->_last_frame.stokes())) {
                if (_animation_object->_reverse_at_end) {
                    _animation_object->_going_forward = false;
                } else if (_animation_object->_looping) {
                    tmp_frame.set_channel(_animation_object->_first_frame.channel());
                    tmp_frame.set_stokes(_animation_object->_first_frame.stokes());
                    _animation_object->_next_frame = tmp_frame;
                } else {
                    recycle_task = false;
                }
            } else {
                _animation_object->_next_frame = tmp_frame;
            }
        } else { // going backwards;
            tmp_frame.set_channel(curr_frame.channel() - delta_frame.channel());
            tmp_frame.set_stokes(curr_frame.stokes() - delta_frame.stokes());

            if ((tmp_frame.channel() < _animation_object->_first_frame.channel()) ||
                (tmp_frame.stokes() < _animation_object->_first_frame.stokes())) {
                if (_animation_object->_reverse_at_end) {
                    _animation_object->_going_forward = true;
                } else if (_animation_object->_looping) {
                    tmp_frame.set_channel(_animation_object->_last_frame.channel());
                    tmp_frame.set_stokes(_animation_object->_last_frame.stokes());
                    _animation_object->_next_frame = tmp_frame;
                } else {
                    recycle_task = false;
                }
            } else {
                _animation_object->_next_frame = tmp_frame;
            }
        }
        _animation_object->_t_last = std::chrono::high_resolution_clock::now();
    }
    return recycle_task;
}

void Session::StopAnimation(int file_id, const CARTA::AnimationFrame& frame) {
    if (!_animation_object) {
        return;
    }

    if (_animation_object->_file_id != file_id) {
        spdlog::error(
            "{} Session::StopAnimation called with file id {}. Expected file id {}", fmt::ptr(this), file_id, _animation_object->_file_id);
        return;
    }

    _animation_object->_stop_called = true;
}

int Session::CalculateAnimationFlowWindow() {
    int gap;

    if (_animation_object->_going_forward) {
        if (_animation_object->_delta_frame.channel()) {
            gap = _animation_object->_current_frame.channel() - (_animation_object->_last_flow_frame).channel();
        } else {
            gap = _animation_object->_current_frame.stokes() - (_animation_object->_last_flow_frame).stokes();
        }
    } else { // going in reverse.
        if (_animation_object->_delta_frame.channel()) {
            gap = (_animation_object->_last_flow_frame).channel() - _animation_object->_current_frame.channel();
        } else {
            gap = (_animation_object->_last_flow_frame).stokes() - _animation_object->_current_frame.stokes();
        }
    }

    return gap;
}

void Session::HandleAnimationFlowControlEvt(CARTA::AnimationFlowControl& message) {
    int gap;

    _animation_object->_last_flow_frame = message.received_frame();

    gap = CalculateAnimationFlowWindow();

    if (_animation_object->_waiting_flow_event) {
        if (gap <= CurrentFlowWindowSize()) {
            _animation_object->_waiting_flow_event = false;
            OnMessageTask* tsk = new AnimationTask(this);
            ThreadManager::QueueTask(tsk);
        }
    }
}

void Session::CheckCancelAnimationOnFileClose(int file_id) {
    if (!_animation_object) {
        return;
    }
    _animation_object->_file_open = false;
    _animation_object->CancelExecution();
}

void Session::CancelExistingAnimation() {
    if (_animation_object) {
        _animation_object->CancelExecution();
    }
}

// *********************************************************************************
// SCRIPTING

void Session::SendScriptingRequest(
    CARTA::ScriptingRequest& message, ScriptingResponseCallback callback, ScriptingSessionClosedCallback session_closed_callback) {
    int scripting_request_id(message.scripting_request_id());
    SendEvent(CARTA::EventType::SCRIPTING_REQUEST, 0, message);
    std::unique_lock<std::mutex> lock(_scripting_mutex);
    _scripting_callbacks[scripting_request_id] = std::make_tuple(callback, session_closed_callback);
}

void Session::OnScriptingResponse(const CARTA::ScriptingResponse& message, uint32_t request_id) {
    int scripting_request_id(message.scripting_request_id());

    std::unique_lock<std::mutex> lock(_scripting_mutex);
    auto callback_iter = _scripting_callbacks.find(scripting_request_id);
    if (callback_iter == _scripting_callbacks.end()) {
        spdlog::warn("Could not find callback for scripting response with request ID {}.", scripting_request_id);
    } else {
        auto [callback, session_closed_callback] = callback_iter->second;
        callback(message.success(), message.message(), message.response());
        _scripting_callbacks.erase(scripting_request_id);
    }
}

void Session::OnScriptingAbort(uint32_t scripting_request_id) {
    std::unique_lock<std::mutex> lock(_scripting_mutex);
    _scripting_callbacks.erase(scripting_request_id);
}

void Session::CloseAllScriptingRequests() {
    std::unique_lock<std::mutex> lock(_scripting_mutex);
    for (auto& [key, callbacks] : _scripting_callbacks) {
        auto [callback, session_closed_callback] = callbacks;
        session_closed_callback();
    }
    _scripting_callbacks.clear();
}

// *********************************************************************************
// Session Management

void Session::StopImageFileList() {
    if (_file_list_handler) {
        _file_list_handler->StopGettingFileList();
    }
}

void Session::StopCatalogFileList() {
    if (_table_controller) {
        _table_controller->StopGettingFileList();
    }
}

void Session::UpdateLastMessageTimestamp() {
    _last_message_timestamp = std::chrono::high_resolution_clock::now();
}

std::chrono::high_resolution_clock::time_point Session::GetLastMessageTimestamp() {
    return _last_message_timestamp;
}

void Session::CloseCachedImage(const std::string& directory, const std::string& file) {
    std::string message;
    std::string fullname = GetResolvedFilename(_top_level_folder, directory, file, message);

    if (!fullname.empty()) {
        for (auto& frame : _frames) {
            frame.second->CloseCachedImage(fullname);
        }
    }
}

// *********************************************************************************
// Image Channel and Channel Map

void Session::AddToSetChannelQueue(CARTA::SetImageChannels message, uint32_t request_id) {
    // Image channel mutex has been locked by SessionManager.
    // Set current channel or channel range, clear queue if new channel/range.
    bool clear_queue(true);
    if (message.has_current_range()) {
        spdlog::debug("Set channel map current range {}-{} channel range {}-{}", message.current_range().min(),
            message.current_range().max(), message.channel_range().min(), message.channel_range().max());

        if (!_channel_map_settings) {
            _channel_map_settings = std::unique_ptr<ChannelMapSettings>(new ChannelMapSettings(message));
        } else {
            clear_queue = _channel_map_settings->SetChannelMap(message);
        }
    } else {
        if (message.channel_map_enabled()) {
            // Keep queued channel map messages
            clear_queue = false;
        } else {
            // Cancel channel map if go to single channel
            if (_channel_map_settings) {
                _channel_map_settings->SetChannelMap(message);
            }
        }
    }

    if (clear_queue) {
        std::pair<CARTA::SetImageChannels, uint32_t> rp;
        while (_set_channel_queues[message.file_id()].try_pop(rp)) {
        }
    } else {
        // Ensure queued messages are executed
        OnMessageTask* tsk = new SetImageChannelsTask(this, message.file_id());
        ThreadManager::QueueTask(tsk);
    }

    _set_channel_queues[message.file_id()].push(std::make_pair(message, request_id));
}

bool Session::IsInChannelMapRange(int file_id, int channel) {
    // Check if channel is in current channel map range for file id.
    return _channel_map_settings && _channel_map_settings->IsInChannelRange(file_id, channel);
}

bool Session::HasValidChannelMapTiles(int file_id, const CARTA::AddRequiredTiles& required_tiles) {
    // Check if any tiles are in current channel map tiles for file id.
    return _channel_map_settings && _channel_map_settings->HasRequiredTiles(file_id, required_tiles);
}

bool Session::GetValidChannelMapTiles(int file_id, const CARTA::AddRequiredTiles& required_tiles, std::vector<int>& valid_tiles) {
    // Return requested tiles which exist in current channel map tiles for file id.
    // Returns whether any tiles are valid.
    return _channel_map_settings && _channel_map_settings->GetValidTiles(file_id, required_tiles, valid_tiles);
}

void Session::HandleChannelMapFlowControlEvt(CARTA::ChannelMapFlowControl& message) {
    _channel_map_received_channel[message.file_id()] = message.received_channel();
}
