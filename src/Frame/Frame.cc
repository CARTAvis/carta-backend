/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "Frame.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <thread>

#include <casacore/images/Images/SubImage.h>
#include <casacore/images/Regions/WCBox.h>
#include <casacore/images/Regions/WCRegion.h>
#include <casacore/lattices/LRegions/LCExtension.h>
#include <casacore/lattices/LRegions/LCSlicer.h>
#include <casacore/lattices/LRegions/LattRegionHolder.h>
#include <casacore/tables/DataMan/TiledFileAccess.h>

#include "DataStream/Compression.h"
#include "DataStream/Contouring.h"
#include "DataStream/Smoothing.h"
#include "ImageStats/StatsCalculator.h"
#include "Logger/Logger.h"
#include "Timer/Timer.h"
#include "Util/Nan.h"

namespace carta {

Frame::Frame(uint32_t session_id, std::shared_ptr<FileLoader> loader, const std::string& hdu)
    : _session_id(session_id),
      _valid(true),
      _loader(loader),
      _tile_pool(std::make_shared<TilePool>()),
      _requested_channel(ImageChannel{0, 0}),
      _moment_generator(nullptr),
      _moment_name_index(0) {
    // Initialize for operator==
    _contour_settings = {std::vector<double>(), CARTA::SmoothingMode::NoSmoothing, 0, 0, 0, 0, 0};

    if (!_loader) {
        _open_image_error = fmt::format("Problem loading image: image type not supported.");
        spdlog::error("Session {}: {}", session_id, _open_image_error);
        _valid = false;
        return;
    }

    // TODO the loader should do this in its own constructor
    try {
        _loader->OpenFile(hdu);
    } catch (casacore::AipsError& err) {
        _open_image_error = err.getMesg();
        spdlog::error("Session {}: {}", session_id, _open_image_error);
        _valid = false;
        return;
    }

    // TODO the loader should do this in its own constructor
    // Get shape and axis values from the loader
    std::string log_message;
    if (!_loader->FindCoordinateAxes(log_message)) {
        _open_image_error = fmt::format("Cannot determine file shape. {}", log_message);
        spdlog::error("Session {}: {}", session_id, _open_image_error);
        _valid = false;
        return;
    }

    _image_shape = _loader->GetShape();
    _axes = _loader->GetAxes();
    _dims = _loader->GetDims();

    // We can't do this in the initializer list because the loader has to open the image to detect the cache type
    _image_cache = CacheGroup::GetCache(loader, _tile_pool);

    // set up image cache
    if (!_image_cache->SetChannel(0, 0)) {
        _open_image_error = fmt::format("Cannot set up image cache. Check log.");
        _valid = false;
        return;
    }

    // Grow the pool for use directly in the frame (TODO: verify whether this number is correct)
    _tile_pool->Grow(omp_get_max_threads());

    try {
        // Resize stats vectors and load data from image, if the format supports it.
        // A failure here shouldn't invalidate the frame
        _loader->LoadImageStats();
    } catch (casacore::AipsError& err) {
        _open_image_error = fmt::format("Problem loading statistics from file: {}", err.getMesg());
        spdlog::warn("Session {}: {}", session_id, _open_image_error);
    }

    _loader->CloseImageIfUpdated();
}

bool Frame::IsValid() {
    return _valid;
}

std::string Frame::GetErrorMessage() {
    return _open_image_error;
}

std::string Frame::GetFileName() {
    std::string filename;

    if (_loader) {
        filename = _loader->GetFileName();
    }

    return filename;
}

std::shared_ptr<casacore::CoordinateSystem> Frame::CoordinateSystem(const StokesSource& stokes_source) {
    if (IsValid()) {
        return _loader->GetCoordinateSystem(stokes_source);
    }
    return std::make_shared<casacore::CoordinateSystem>();
}

casacore::IPosition Frame::ImageShape(const StokesSource& stokes_source) {
    casacore::IPosition ipos;
    if (!IsValid()) {
        return ipos;
    }
    if (stokes_source.IsOriginalImage()) {
        ipos = _image_shape;
    } else {
        auto image = _loader->GetStokesImage(stokes_source);
        if (image) {
            ipos = image->shape();
        } else {
            spdlog::error("Failed to compute the stokes image!");
        }
    }
    return ipos;
}

AxesInfo Frame::Axes() {
    return _axes;
}

DimsInfo Frame::Dims() {
    return _dims;
}

size_t Frame::Width() {
    return _dims.width;
}

size_t Frame::Height() {
    return _dims.height;
}

size_t Frame::Depth() {
    return _dims.depth;
}

size_t Frame::NumStokes() {
    return _dims.num_stokes;
}

ImageChannel Frame::CurrentChannel() {
    std::lock_guard<std::mutex> guard(_channel_mutex);
    return _requested_channel;
}

ImageChannel Frame::RequestedChannel() {
    return _requested_channel;
}

int Frame::CurrentZ() {
    return CurrentChannel().z;
}

int Frame::CurrentStokes() {
    return CurrentChannel().stokes;
}

int Frame::SpectralAxis() {
    return _axes.spectral;
}

int Frame::StokesAxis() {
    return _axes.stokes;
}

int Frame::XAxis() {
    return _axes.x;
}

int Frame::YAxis() {
    return _axes.y;
}

int Frame::ZAxis() {
    return _axes.z;
}

bool Frame::GetBeams(std::vector<CARTA::Beam>& beams) {
    std::string error;
    bool beams_ok = _loader->GetBeams(beams, error);
    _loader->CloseImageIfUpdated();

    if (!beams_ok) {
        spdlog::warn("Session {}: {}", _session_id, error);
    }

    return beams_ok;
}

StokesSlicer Frame::GetImageSlicer(const AxisRange& z_range, int stokes) {
    return _loader->GetImageSlicer(z_range, stokes);
}

StokesSlicer Frame::GetImageSlicer(const AxisRange& x_range, const AxisRange& y_range, const AxisRange& z_range, int stokes) {
    return _loader->GetImageSlicer(x_range, y_range, z_range, stokes);
}

casacore::Slicer Frame::GetLoaderSlicer(const StokesSlicer& stokes_slicer) {
    return _loader->GetLoaderSlicer(stokes_slicer);
}

bool Frame::CheckZ(int z) {
    return ((z >= 0) && (z < Depth()));
}

bool Frame::CheckStokes(int stokes) {
    return (((stokes >= 0) && (stokes < NumStokes())) || Stokes::IsComputed(stokes));
}

bool Frame::ZStokesChanged(int z, int stokes) {
    auto requested = RequestedChannel();
    return (z != requested.z || stokes != requested.stokes);
}

void Frame::WaitForTaskCancellation() {
    _connected = false; // file closed
    StopMomentCalc();
    std::unique_lock lock(GetActiveTaskMutex());
}

bool Frame::IsConnected() {
    return _connected; // whether file is to be closed
}

// ********************************************************************
// Image parameters: view, z/stokes, slicers for data cache

bool Frame::SetImageChannels(int new_z, int new_stokes, std::string& message) {
    if (!_valid) {
        message = "No file loaded";
        return false;
    }

    if (!CheckZ(new_z) || !CheckStokes(new_stokes)) {
        message = fmt::format("Channel {} or Stokes {} is invalid in image", new_z, new_stokes);
        return false;
    }

    int stokes_index;
    if (Stokes::IsComputed(new_stokes) && !GetStokesTypeIndex(Stokes::Name(Stokes::Get(new_stokes)), stokes_index)) {
        message = fmt::format("Stokes {} cannot be computed from this image", new_stokes);
        return false;
    }

    std::lock_guard<std::mutex> guard(_channel_mutex);
    _channel_map_z.clear();

    if (!ZStokesChanged(new_z, new_stokes)) {
        // Disable the channel map, and load the channel if an earlier load failed
        if (!_image_cache->SetChannel(new_z, new_stokes)) {
            message = fmt::format("Cannot load channel {} and Stokes {}", new_z, new_stokes);
        }
        return false;
    }

    // Set the index first, so that tasks for the old channel can stop early
    const ImageChannel previous = _requested_channel;
    _requested_channel = {new_z, new_stokes};
    if (!_image_cache->SetChannel(new_z, new_stokes)) {
        _requested_channel = previous;
        if (!_image_cache->SetChannel(previous.z, previous.stokes)) {
            spdlog::error("Cannot load the previous channel {} and Stokes {} again.", previous.z, previous.stokes);
        }
        message = fmt::format("Cannot load channel {} and Stokes {}", new_z, new_stokes);
        return false;
    }
    return true;
}

bool Frame::SetImageChannels(int new_z, const std::set<int>& channel_map_z, std::string& message) {
    if (!_valid) {
        message = "No file loaded";
        return false;
    }

    if (!CheckZ(new_z)) {
        message = fmt::format("Channel {} is invalid in image", new_z);
        return false;
    }

    std::lock_guard<std::mutex> guard(_channel_mutex);
    if (!_image_cache->SetChannelMapChannel(new_z, RequestedChannel().stokes)) {
        message = fmt::format("Cannot load channel {}", new_z);
        return false;
    }
    _channel_map_z = channel_map_z;
    return true;
}

bool Frame::SetCursor(float x, float y) {
    std::lock_guard<std::mutex> guard(_cursor_mutex);
    bool changed = ((x != _cursor.x) || (y != _cursor.y));
    _cursor = PointXy(x, y);
    return changed;
}

PointXy Frame::Cursor() {
    std::lock_guard<std::mutex> guard(_cursor_mutex);
    return _cursor;
}

// ****************************************************
// Raster Data

SharedAlignedDataPtr<float> Frame::GetChannel(int z_index, int stokes_index) {
    if (auto channel = _image_cache->GetChannel(z_index, stokes_index)) {
        return channel;
    }

    try {
        // Not page-aligned, because glibc then cannot reuse the memory of the last read. Cube histograms were 50% slower.
        SharedAlignedDataPtr<float> data(new float[_dims.xy_size]);
        return _loader->GetChannel(z_index, stokes_index, data.get()) ? data : nullptr;
    } catch (const std::bad_alloc&) {
        spdlog::error("Not enough memory for channel {}.", z_index);
        return nullptr;
    }
}

SharedAlignedDataPtr<float> Frame::GetAndKeepChannel(int z_index, int stokes_index) {
    std::unique_lock<std::mutex> lock(_channel_mutex);
    _image_cache->KeepChannel(z_index, stokes_index);
    lock.unlock();
    return GetChannel(z_index, stokes_index);
}

SharedAlignedDataPtr<float> Frame::GetSlice(const StokesSlicer& stokes_slicer) {
    try {
        SharedAlignedDataPtr<float> data(new float[stokes_slicer.slicer.length().product()]);
        bool data_ok = _image_cache->GetSlice(stokes_slicer, data.get()) || _loader->GetSlice(stokes_slicer, data.get());
        return data_ok ? data : nullptr;
    } catch (const std::bad_alloc&) {
        spdlog::error("Not enough memory for an image slice.");
        return nullptr;
    }
}

bool Frame::GetRasterData(int z, int stokes, std::vector<float>& image_data, CARTA::ImageBounds& bounds, int mip, bool mean_filter) {
    // apply bounds and downsample image cache
    if (!_valid) {
        return false;
    }

    const int x = bounds.x_min();
    const int y = bounds.y_min();
    const int req_height = bounds.y_max() - y;
    const int req_width = bounds.x_max() - x;

    // check bounds
    if ((req_height < 0) || (req_width < 0)) {
        return false;
    }
    if ((_dims.height < (y + req_height)) || (_dims.width < (x + req_width))) {
        return false;
    }
    // check mip; cannot divide by zero
    if (mip <= 0) {
        return false;
    }

    // size returned vector
    size_t num_rows_region = std::ceil((float)req_height / mip);
    size_t row_length_region = std::ceil((float)req_width / mip);
    image_data.resize(num_rows_region * row_length_region);
    int num_image_columns = _dims.width;
    int num_image_rows = _dims.height;

    Timer t;

    auto channel = GetChannel(z, stokes);
    if (!channel) {
        return false;
    }

    if (mean_filter && mip > 1) {
        // Perform down-sampling by calculating the mean for each MIPxMIP block
        BlockSmooth(channel.get(), image_data.data(), num_image_columns, num_image_rows, row_length_region, num_rows_region, x, y, mip);
    } else {
        // Nearest neighbour filtering
        NearestNeighbor(channel.get(), image_data.data(), num_image_columns, row_length_region, num_rows_region, x, y, mip);
    }

    auto dt = t.Elapsed();
    spdlog::performance("{} filter {}x{} raster data to {}x{} in {:.3f} ms at {:.3f} MPix/s",
        (mean_filter && mip > 1) ? "Mean" : "Nearest neighbour", req_height, req_width, num_rows_region, row_length_region, dt.ms(),
        (float)(num_rows_region * row_length_region) / dt.us());

    return true;
}

// Tile data
bool Frame::FillRasterTileData(CARTA::RasterTileData& raster_tile_data, const Tile& tile, int z, int stokes,
    CARTA::CompressionType compression_type, float compression_quality, bool is_current_z, bool& error) {
    // Early exit if z or stokes has changed and using current z
    if (is_current_z && ZStokesChanged(z, stokes)) {
        return false;
    } else if (!is_current_z && stokes != RequestedChannel().stokes) {
        return false;
    }

    raster_tile_data.set_channel(z);
    raster_tile_data.set_stokes(stokes);
    raster_tile_data.set_compression_type(compression_type);

    if (raster_tile_data.tiles_size()) {
        raster_tile_data.clear_tiles();
    }

    CARTA::TileData* tile_ptr = raster_tile_data.add_tiles();
    tile_ptr->set_layer(tile.layer);
    tile_ptr->set_x(tile.x);
    tile_ptr->set_y(tile.y);

    auto tile_data_ptr = _tile_pool->Pull();
    int tile_width;
    int tile_height;

    if (GetRasterTileData(z, stokes, tile_data_ptr, tile, tile_width, tile_height, error, is_current_z)) {
        size_t tile_image_data_size = sizeof(float) * tile_data_ptr->size(); // tile image data size in bytes

        if (is_current_z && ZStokesChanged(z, stokes)) {
            return false;
        } else if (!is_current_z && stokes != RequestedChannel().stokes) {
            return false;
        }
        tile_ptr->set_width(tile_width);
        tile_ptr->set_height(tile_height);
        if (compression_type == CARTA::CompressionType::NONE) {
            tile_ptr->set_image_data(tile_data_ptr->data(), sizeof(float) * tile_data_ptr->size());
            return true;
        } else if (compression_type == CARTA::CompressionType::ZFP) {
            auto nan_encodings = GetNanEncodingsBlock(*tile_data_ptr, 0, tile_width, tile_height);
            tile_ptr->set_nan_encodings(nan_encodings.data(), sizeof(int32_t) * nan_encodings.size());

            if (is_current_z && ZStokesChanged(z, stokes)) {
                return false;
            } else if (!is_current_z && stokes != RequestedChannel().stokes) {
                return false;
            }

            Timer t;

            // compress the data
            std::vector<char> compression_buffer;
            size_t compressed_size;

            // originally requested precision
            int requested_precision(lround(compression_quality));

            auto find_precision = [&](const auto& self, int current, float previous_ratio) -> int {
                Compress(*tile_data_ptr, 0, compression_buffer, compressed_size, tile_width, tile_height, current);
                float compression_ratio = (float)tile_image_data_size / compressed_size;

                // Very large ratio, probably caused by a NaN block: precision makes no difference
                if (compression_ratio == previous_ratio) {
                    return current;
                }

                // Acceptable ratio or no higher precisions to try
                if (compression_ratio <= 20 || current == MAX_COMPRESSION_QUALITY) {
                    return current;
                }

                // Otherwise try a higher precision
                int next((current + MAX_COMPRESSION_QUALITY + 1) / 2);
                return self(self, next, compression_ratio);
            };

            // attempt to select a precision which results in a compression ratio below an acceptable threshold
            int precision(find_precision(find_precision, requested_precision, -1));
            if (precision > requested_precision) {
                spdlog::debug("Upgraded precision to {} (originally requested precision: {}).", precision, requested_precision);
            }

            raster_tile_data.set_compression_quality((float)precision);
            tile_ptr->set_image_data(compression_buffer.data(), compressed_size);

            // Measure duration for compress tile data
            auto dt = t.Elapsed();
            spdlog::performance("Compress {}x{} tile data in {:.3f} ms at {:.3f} MPix/s", tile_width, tile_height, dt.ms(),
                (float)(tile_width * tile_height) / dt.us());

            if (is_current_z) {
                return !(ZStokesChanged(z, stokes));
            } else {
                return stokes == RequestedChannel().stokes;
            }
        }
    }

    return false;
}

bool Frame::GetRasterTileData(int z, int stokes, std::shared_ptr<std::vector<float>>& tile_data_ptr, const Tile& tile, int& width,
    int& height, bool& error, bool is_current_z) {
    int mip = Tile::LayerToMip(tile.layer, _dims.width, _dims.height, TILE_SIZE, TILE_SIZE);
    if (mip == -1) {
        spdlog::error("Invalid tile layer {} for image size {}x{}.", tile.layer, _dims.width, _dims.height);
        error = true;
        return false;
    }
    int tile_size_original = TILE_SIZE * mip;

    // crop to image size
    CARTA::ImageBounds bounds;
    bounds.set_x_min(std::max(0, tile.x * tile_size_original));
    bounds.set_x_max(std::min((int)_dims.width, (tile.x + 1) * tile_size_original));
    bounds.set_y_min(std::max(0, tile.y * tile_size_original));
    bounds.set_y_max(std::min((int)_dims.height, (tile.y + 1) * tile_size_original));

    const int req_height = bounds.y_max() - bounds.y_min();
    const int req_width = bounds.x_max() - bounds.x_min();
    if (req_width <= 0 || req_height <= 0) { // tile is outside the image
        return false;
    }
    width = std::ceil((float)req_width / mip);
    height = std::ceil((float)req_height / mip);

    bool loaded_data(0);

    if (mip > 1 && !Stokes::IsComputed(stokes)) {
        // Try to load downsampled tile from mipmap
        loaded_data = _loader->GetDownsampledRasterData(*tile_data_ptr, z, stokes, bounds, mip);
    } else if (auto cache_tile_ptr = _image_cache->GetTile(z, stokes, mip, bounds.x_min(), bounds.y_min())) {
        // The tile cache has full-resolution tiles only, and is not used when contours are enabled
        tile_data_ptr->assign(cache_tile_ptr->begin(), cache_tile_ptr->end());
        loaded_data = true;
    }

    if (!loaded_data && is_current_z) {
        // Wait for a channel change in progress, and do not read a channel that is no longer needed or that failed to load
        const auto current = CurrentChannel();
        if (z != current.z || stokes != current.stokes) {
            return false;
        }
    }

    // Without the full channel in the cache, read only the tile
    if (!loaded_data && mip == 1 && !_image_cache->HasChannel(z, stokes)) {
        auto slicer = GetImageSlicer(
            AxisRange(bounds.x_min(), bounds.x_max() - 1), AxisRange(bounds.y_min(), bounds.y_max() - 1), AxisRange(z), stokes);
        tile_data_ptr->resize(width * height);
        return _loader->GetSlice(slicer, tile_data_ptr->data());
    }

    // Fall back to using the full image cache.
    if (!loaded_data) {
        loaded_data = GetRasterData(z, stokes, *tile_data_ptr, bounds, mip, true);
    }

    return loaded_data;
}

// ****************************************************
// Contour Data

bool Frame::SetContourParameters(const CARTA::SetContourParameters& message) {
    ContourSettings new_settings = {std::vector<double>(message.levels().begin(), message.levels().end()), message.smoothing_mode(),
        message.smoothing_factor(), message.decimation_factor(), message.compression_level(), message.contour_chunk_size(),
        message.reference_file_id()};

    std::lock_guard<std::mutex> guard(_channel_mutex);

    // Contours have been toggled on or off
    bool enabled(!_contour_settings.levels.empty());
    bool new_enabled(!new_settings.levels.empty());
    if (enabled != new_enabled) {
        _image_cache->SetContoursEnabled(new_enabled);
    }

    if (_contour_settings != new_settings) {
        _contour_settings = new_settings;
        return true;
    }
    return false;
}

ContourSettings Frame::GetContourParameters() {
    std::lock_guard<std::mutex> guard(_channel_mutex);
    return _contour_settings;
}

bool Frame::ContourImage(ContourCallback& partial_contour_callback, int z, int stokes, const ContourSettings& settings) {
    double scale = 1.0;
    double offset = 0;
    bool smooth_successful = false;
    std::vector<std::vector<float>> vertex_data;
    std::vector<std::vector<int>> index_data;

    // TODO: refactor to decouple downsampling from GetRasterData and unify these cases
    if (settings.smoothing_factor <= 1 || settings.smoothing_mode != CARTA::SmoothingMode::BlockAverage) {
        auto channel = GetChannel(z, stokes);
        if (!channel) {
            return false;
        }

        // No smoothing
        if (settings.smoothing_mode == CARTA::SmoothingMode::NoSmoothing || settings.smoothing_factor <= 1) {
            TraceContours(channel.get(), _dims.width, _dims.height, scale, offset, settings.levels, vertex_data, index_data,
                settings.chunk_size, partial_contour_callback);
            return true;
        }

        // Gaussian blur
        if (settings.smoothing_mode == CARTA::SmoothingMode::GaussianBlur) {
            // Smooth the image from cache
            int mask_size = (settings.smoothing_factor - 1) * 2 + 1;
            int64_t kernel_width = (mask_size - 1) / 2;

            int64_t source_width = _dims.width;
            int64_t source_height = _dims.height;
            int64_t dest_width = _dims.width - (2 * kernel_width);
            int64_t dest_height = _dims.height - (2 * kernel_width);
            std::unique_ptr<float[]> dest_array(new float[dest_width * dest_height]);

            smooth_successful = GaussianSmooth(
                channel.get(), dest_array.get(), source_width, source_height, dest_width, dest_height, settings.smoothing_factor);

            // The data is no longer needed
            channel.reset();

            if (smooth_successful) {
                // Perform contouring with an offset based on the Gaussian smoothing apron size
                offset = settings.smoothing_factor - 1;
                TraceContours(dest_array.get(), dest_width, dest_height, scale, offset, settings.levels, vertex_data, index_data,
                    settings.chunk_size, partial_contour_callback);
                return true;
            }
        }
    } else {
        // Block averaging
        std::vector<float> raster_data;
        CARTA::ImageBounds image_bounds = Message::ImageBounds(0, _dims.width, 0, _dims.height);
        if (GetRasterData(z, stokes, raster_data, image_bounds, settings.smoothing_factor, true)) {
            // Perform contouring with an offset based on the block size, and a scale factor equal to block size
            offset = 0;
            scale = settings.smoothing_factor;
            size_t dest_width = ceil(double(image_bounds.x_max()) / settings.smoothing_factor);
            size_t dest_height = ceil(double(image_bounds.y_max()) / settings.smoothing_factor);
            TraceContours(raster_data.data(), dest_width, dest_height, scale, offset, settings.levels, vertex_data, index_data,
                settings.chunk_size, partial_contour_callback);
            return true;
        }
        spdlog::warn("Smoothing mode not implemented yet!");
        return false;
    }

    return false;
}

// ****************************************************
// Histogram Requirements and Data

bool Frame::SetHistogramRequirements(int region_id, const std::vector<CARTA::HistogramConfig>& configs) {
    // Set histogram requirements for image or cube
    if ((region_id > IMAGE_REGION_ID) || (region_id < CUBE_REGION_ID)) { // does not handle other regions
        return false;
    }

    std::lock_guard<std::mutex> guard(_stats_mutex);
    if (region_id == IMAGE_REGION_ID) {
        _image_histogram_configs.clear();
    } else {
        _cube_histogram_configs.clear();
    }

    for (const auto& histogram_config : configs) {
        // set histogram requirements for histogram widgets
        HistogramConfig config(histogram_config);
        if (region_id == IMAGE_REGION_ID) {
            // only add histogram config for an image which is not the same with the one for image rendering
            _image_histogram_configs.push_back(config);
        } else {
            _cube_histogram_configs.push_back(config);
        }
    }

    return true;
}

bool Frame::FillRegionHistogramData(std::function<void(CARTA::RegionHistogramData histogram_data)> region_histogram_callback, int region_id,
    int file_id, bool channel_changed) {
    // fill histogram message for image plane or cube
    if ((region_id > IMAGE_REGION_ID) || (region_id < CUBE_REGION_ID)) { // does not handle other regions
        return false;
    }

    std::vector<HistogramConfig> requirements;
    std::unique_lock<std::mutex> lock(_stats_mutex);
    if (region_id == IMAGE_REGION_ID) {
        requirements = _image_histogram_configs;
        if (channel_changed) {
            requirements.push_back(HistogramConfig()); // add a histogram config for image rendering
        }
    } else {
        requirements = _cube_histogram_configs;
    }
    lock.unlock();

    int stokes;
    bool have_valid_histogram(false);
    const auto current = CurrentChannel();
    if (!IsConnected()) { // the file was closed while this waited
        return false;
    }
    for (auto& histogram_config : requirements) {
        Timer t;

        // Set channel
        int z = histogram_config.channel;
        if ((z == CURRENT_Z) || (Depth() == 1)) {
            z = current.z;
        }

        // Use number of bins in requirements
        int num_bins = histogram_config.num_bins;

        // Set stokes
        if (!GetStokesTypeIndex(histogram_config.coordinate, stokes, current.stokes)) {
            continue;
        }

        // create and fill region histogram data message
        auto histogram_data = Message::RegionHistogramData(file_id, region_id, z, stokes, 1.0, histogram_config);
        auto* histogram = histogram_data.mutable_histograms();

        // Fill histogram submessage from loader cache, if any
        bool histogram_filled = !histogram_config.fixed_bounds && FillHistogramFromLoaderCache(z, stokes, num_bins, histogram);

        if (!histogram_filled) {
            // must calculate cube histogram from Session
            if ((region_id == CUBE_REGION_ID) || (z == ALL_Z)) {
                return false;
            }

            // calculate image histogram
            BasicStats<float> stats;
            SharedAlignedDataPtr<float> channel; // tiled images do not cache it, so do not read it twice
            if (GetBasicStats(z, stokes, stats, &channel)) {
                // Set histogram bounds
                auto bounds = histogram_config.GetBounds(stats);

                // Fill histogram submessage from Frame cache, if any
                histogram_filled = FillHistogramFromFrameCache(z, stokes, num_bins, bounds, histogram);

                if (!histogram_filled) {
                    Histogram hist;
                    histogram_filled = CalculateHistogram(region_id, z, stokes, num_bins, bounds, hist, channel);
                    if (histogram_filled) {
                        FillHistogram(histogram, stats, hist);
                    }
                }
            }

            if (histogram_filled) {
                auto dt = t.Elapsed();
                spdlog::performance("Fill image histogram in {:.3f} ms at {:.3f} MPix/s", dt.ms(), (float)stats.num_pixels / dt.us());
                region_histogram_callback(histogram_data); // send region histogram data message
            }
        } else {
            region_histogram_callback(histogram_data); // send region histogram data message
        }

        have_valid_histogram |= histogram_filled;
    }

    return have_valid_histogram; // true if any histograms filled
}

int Frame::AutoBinSize() {
    return int(std::max(sqrt(_dims.width * _dims.height), 2.0));
}

bool Frame::FillHistogramFromLoaderCache(int z, int stokes, int num_bins, CARTA::Histogram* histogram) {
    // Fill the Histogram submessage from the loader cache
    auto& current_stats = _loader->GetImageStats(stokes, z);
    if (current_stats.valid) {
        int image_num_bins(current_stats.histogram_bins.size());
        if ((num_bins == AUTO_BIN_SIZE) || (num_bins == image_num_bins)) {
            double min_val(current_stats.basic_stats[CARTA::StatsType::Min]);
            double max_val(current_stats.basic_stats[CARTA::StatsType::Max]);
            double mean(current_stats.basic_stats[CARTA::StatsType::Mean]);
            double std_dev(current_stats.basic_stats[CARTA::StatsType::Sigma]);

            // fill message
            double bin_width = (max_val - min_val) / image_num_bins;
            double first_bin_center = min_val + (bin_width / 2.0);
            FillHistogram(histogram, image_num_bins, bin_width, first_bin_center, current_stats.histogram_bins, mean, std_dev);
            // histogram cached in loader
            return true;
        }
    }
    return false;
}

bool Frame::FillHistogramFromFrameCache(int z, int stokes, int num_bins, const HistogramBounds& bounds, CARTA::Histogram* histogram) {
    // Get stats and histogram results from cache; also used for cube histogram
    if (num_bins == AUTO_BIN_SIZE) {
        num_bins = AutoBinSize();
    }

    bool have_histogram(false);
    Histogram hist;
    if (z == ALL_Z) {
        have_histogram = GetCachedCubeHistogram(stokes, num_bins, bounds, hist);
    } else {
        have_histogram = GetCachedImageHistogram(z, stokes, num_bins, bounds, hist);
    }

    if (have_histogram) {
        // add stats to message
        BasicStats<float> stats;
        if (GetBasicStats(z, stokes, stats)) {
            FillHistogram(histogram, stats, hist);
        }
    }
    return have_histogram;
}

bool Frame::GetBasicStats(int z, int stokes, BasicStats<float>& stats, SharedAlignedDataPtr<float>* channel_data) {
    // Return basic stats from cache, or calculate (no loader option); also used for cube histogram
    std::unique_lock<std::mutex> lock(_stats_mutex);
    if (z == ALL_Z) { // cube
        if (_cube_basic_stats.count(stokes)) {
            stats = _cube_basic_stats[stokes]; // get from cache
            return true;
        }
        return false; // calculate and cache in Session
    } else {
        ChannelKey cache_key(stokes, z);
        if (_image_basic_stats.count(cache_key)) {
            stats = _image_basic_stats[cache_key]; // get from cache
            return true;
        }
        lock.unlock();

        auto channel = channel_data ? GetAndKeepChannel(z, stokes) : GetChannel(z, stokes);
        if (!channel) {
            return false;
        }

        // calculate stats
        CalcBasicStats(stats, channel.get(), _dims.xy_size);

        // cache results
        lock.lock();
        _image_basic_stats[cache_key] = stats;
        if (channel_data) {
            *channel_data = channel;
        }
        return true;
    }
    return false;
}

bool Frame::GetCachedImageHistogram(int z, int stokes, int num_bins, const HistogramBounds& bounds, Histogram& hist) {
    // Get image histogram results from cache
    std::lock_guard<std::mutex> guard(_stats_mutex);
    ChannelKey cache_key(stokes, z);
    if (_image_histograms.count(cache_key)) {
        // get from cache if correct num_bins
        auto results_for_key = _image_histograms[cache_key];

        for (auto& result : results_for_key) {
            if (result.GetNbins() == num_bins && result.GetBounds() == bounds) {
                hist = result;
                return true;
            }
        }
    }
    return false;
}

bool Frame::GetCachedCubeHistogram(int stokes, int num_bins, const HistogramBounds& bounds, Histogram& hist) {
    // Get cube histogram results from cache
    std::lock_guard<std::mutex> guard(_stats_mutex);
    if (_cube_histograms.count(stokes)) {
        for (auto& result : _cube_histograms[stokes]) {
            // get from cache if correct num_bins
            if (result.GetNbins() == num_bins && result.GetBounds() == bounds) {
                hist = result;
                return true;
            }
        }
    }
    return false;
}

bool Frame::CalculateHistogram(
    int region_id, int z, int stokes, int num_bins, const HistogramBounds& bounds, Histogram& hist, SharedAlignedDataPtr<float> channel) {
    // Calculate histogram for given parameters, return results
    if ((region_id > IMAGE_REGION_ID) || (region_id < CUBE_REGION_ID)) { // does not handle other regions
        return false;
    }

    if (z == ALL_Z) {
        return false; // calculation only for a specific z, even for cube histograms
    }

    if (num_bins == AUTO_BIN_SIZE) {
        num_bins = AutoBinSize();
    }

    if (!channel) {
        channel = region_id == IMAGE_REGION_ID ? GetAndKeepChannel(z, stokes) : GetChannel(z, stokes);
    }
    if (!channel) {
        return false;
    }

    hist = CalcHistogram(num_bins, bounds, channel.get(), _dims.xy_size);

    // cache image histogram
    if ((region_id == IMAGE_REGION_ID) || (Depth() == 1)) {
        ChannelKey cache_key(stokes, z);
        std::lock_guard<std::mutex> guard(_stats_mutex);
        _image_histograms[cache_key].push_back(hist);
    }

    return true;
}

bool Frame::GetCubeHistogramConfig(HistogramConfig& config) {
    std::lock_guard<std::mutex> guard(_stats_mutex);
    bool have_config(!_cube_histogram_configs.empty());
    if (have_config) {
        config = _cube_histogram_configs[0];
    }
    return have_config;
}

void Frame::CacheCubeStats(int stokes, BasicStats<float>& stats) {
    std::lock_guard<std::mutex> guard(_stats_mutex);
    _cube_basic_stats[stokes] = stats;
}

void Frame::CacheCubeHistogram(int stokes, Histogram& hist) {
    std::lock_guard<std::mutex> guard(_stats_mutex);
    _cube_histograms[stokes].push_back(hist);
}

// ****************************************************
// Stats Requirements and Data

bool Frame::SetStatsRequirements(int region_id, const std::vector<CARTA::SetStatsRequirements_StatsConfig>& configs) {
    if (region_id != IMAGE_REGION_ID) {
        return false;
    }

    std::lock_guard<std::mutex> guard(_stats_mutex);
    _image_required_stats = configs;
    return true;
}

bool Frame::FillRegionStatsData(std::function<void(CARTA::RegionStatsData stats_data)> stats_data_callback, int region_id, int file_id) {
    if (region_id != IMAGE_REGION_ID) {
        return false;
    }

    std::unique_lock<std::mutex> lock(_stats_mutex);
    const auto requirements = _image_required_stats;
    lock.unlock();
    if (requirements.empty()) {
        return false; // not requested
    }

    const auto [z, current_stokes] = CurrentChannel();
    if (!IsConnected()) { // the file was closed while this waited
        return false;
    }

    for (auto stats_config : requirements) {
        // Get stokes index
        int stokes;
        if (!GetStokesTypeIndex(stats_config.coordinate(), stokes, current_stokes)) {
            continue;
        }

        // Set response message
        auto stats_data = Message::RegionStatsData(file_id, region_id, z, stokes);

        // Set required stats types
        std::vector<CARTA::StatsType> required_stats;
        for (int i = 0; i < stats_config.stats_types_size(); ++i) {
            required_stats.push_back(stats_config.stats_types(i));
        }

        // Use loader image stats
        auto& image_stats = _loader->GetImageStats(stokes, z);
        if (image_stats.full) {
            FillStatistics(stats_data, required_stats, image_stats.basic_stats);
            stats_data_callback(stats_data);
            continue;
        }

        // Use cached stats if they have every required type
        ChannelKey cache_key(stokes, z);
        lock.lock();
        auto cached = _image_stats.find(cache_key);
        auto has_type = [&](CARTA::StatsType type) { return cached->second.count(type) > 0; };
        const bool is_cached = cached != _image_stats.end() && std::all_of(required_stats.begin(), required_stats.end(), has_type);
        auto cached_stats = is_cached ? cached->second : std::map<CARTA::StatsType, double>();
        lock.unlock();
        if (is_cached) {
            FillStatistics(stats_data, required_stats, cached_stats);
            stats_data_callback(stats_data);
            continue;
        }

        Timer t;
        // Calculate stats map using slicer
        StokesSlicer stokes_slicer = GetImageSlicer(AxisRange(z), stokes);
        bool per_z(false);
        std::map<CARTA::StatsType, std::vector<double>> stats_vector_map;
        if (GetSlicerStats(stokes_slicer, required_stats, per_z, stats_vector_map)) {
            // convert vector to single value in map
            std::map<CARTA::StatsType, double> stats_map;
            for (auto& value : stats_vector_map) {
                stats_map[value.first] = value.second[0];
            }

            // complete message
            FillStatistics(stats_data, required_stats, stats_map);
            stats_data_callback(stats_data);

            // Add to the cache, and keep the types that other requests cached
            lock.lock();
            auto& cache = _image_stats[cache_key];
            for (const auto& [type, value] : stats_map) {
                cache[type] = value;
            }
            lock.unlock();

            spdlog::performance("Fill image stats in {:.3f} ms", t.Elapsed().ms());
        }
    }

    return true;
}

// ****************************************************
// Spatial Requirements and Data

void Frame::SetSpatialRequirements(const std::vector<CARTA::SetSpatialRequirements_SpatialConfig>& configs) {
    std::lock_guard<std::mutex> guard(_cursor_mutex);
    _cursor_spatial_configs = configs;
}

bool Frame::FillSpatialProfileData(std::vector<CARTA::SpatialProfileData>& spatial_profile_messages) {
    std::unique_lock<std::mutex> lock(_cursor_mutex);
    auto cursor = _cursor;
    auto configs = _cursor_spatial_configs;
    lock.unlock();

    return FillSpatialProfileData(cursor, configs, spatial_profile_messages, true);
}

bool Frame::FillSpatialProfileData(PointXy point, std::vector<CARTA::SetSpatialRequirements_SpatialConfig> configs,
    std::vector<CARTA::SpatialProfileData>& spatial_profile_messages, bool is_cursor) {
    // Fill spatial profile message for cursor/point region only
    // Send even if no requirements, to update value of data at cursor/point region

    // frontend does not set cursor/point region outside of image, but just in case:
    if (!point.InImage(_dims.width, _dims.height)) {
        return false;
    }

    Timer t;

    // The starting index of the tile which contains this index.
    // A custom tile size can be specified so that this can be reused to calculate a chunk index.
    auto tile_index = [](int index, int size = TILE_SIZE) { return (index / size) * size; };

    auto same_chunk = [&](int index1, int index2) { return tile_index(index1, CHUNK_SIZE) == tile_index(index2, CHUNK_SIZE); };

    // The real size of the tile with this starting index, given the full size of this dimension
    auto tile_size = [](int tile_index, int total_size) { return std::min(TILE_SIZE, total_size - tile_index); };

    int x, y;
    point.ToIndex(x, y); // convert float to index into image array

    // Another thread can change the current channel, so read it once
    const auto [current_z, current_stokes] = CurrentChannel();
    if (!IsConnected()) { // the file was closed while this waited
        return false;
    }

    float cursor_value_with_current_stokes(0.0);

    // Get the cursor value with current stokes

    {
        // First try full channel (channel cache or tile cache with contours enabled)
        if (auto channel_data = _image_cache->GetChannel(current_z, current_stokes)) {
            cursor_value_with_current_stokes = channel_data[(y * _dims.width) + x];
        } else {
            // Then try full-resolution tile
            int tile_x = tile_index(x);
            int tile_y = tile_index(y);
            if (auto tile = _image_cache->GetTile(current_z, current_stokes, 1, tile_x, tile_y)) {
                auto tile_width = tile_size(tile_x, _dims.width);
                cursor_value_with_current_stokes = (*tile)[((y - tile_y) * tile_width) + (x - tile_x)];
            } else if (auto slice = GetSlice(GetImageSlicer(AxisRange(x), AxisRange(y), AxisRange(current_z), current_stokes))) {
                cursor_value_with_current_stokes = slice[0];
            } else {
                return false;
            }
        }
    }

    if (configs.empty()) { // Only send a spatial data message for the cursor value with current stokes
        auto spatial_profile_message = Message::SpatialProfileData(x, y, current_z, current_stokes, cursor_value_with_current_stokes);
        spatial_profile_messages.push_back(spatial_profile_message);
        return true;
    }

    // When spatial configs is not empty
    // Get point region spatial configs with respect to the stokes (key)
    std::unordered_map<int, std::vector<CARTA::SetSpatialRequirements_SpatialConfig>> stokes_configs;
    for (auto& config : configs) {
        // Get stokes
        int stokes;
        if (!GetStokesTypeIndex(config.coordinate(), stokes, current_stokes)) {
            continue;
        }
        stokes_configs[stokes].push_back(config);
    }

    // Get point region spatial profile data with respect to the stokes (key)
    for (auto& [stokes_index, stokes_config] : stokes_configs) {
        bool is_current_stokes(stokes_index == current_stokes);
        float cursor_value(0.0);

        // Get the cursor value with stokes
        if (is_current_stokes) {
            cursor_value = cursor_value_with_current_stokes;
        } else {
            StokesSlicer stokes_slicer = GetImageSlicer(AxisRange(x), AxisRange(y), AxisRange(current_z), stokes_index);
            if (auto slice = GetSlice(stokes_slicer)) {
                cursor_value = slice[0];
            } else {
                continue;
            }
        }

        // set message fields
        auto spatial_profile_message = Message::SpatialProfileData(x, y, current_z, stokes_index, cursor_value);

        // add profiles
        std::vector<float> profile;

        // for each widget config with the same stokes setting
        for (auto& spatial_config : stokes_config) {
            std::string coordinate(spatial_config.coordinate());
            bool is_x_profile(coordinate.back() == 'x');
            bool is_y_profile(coordinate.back() == 'y');
            size_t start(spatial_config.start());
            size_t end(spatial_config.end());
            int mip(spatial_config.mip());

            if (!end) {
                end = is_x_profile ? _dims.width : _dims.height;
            }

            int requested_start(start);
            int requested_end(end);
            int decimated_start(start);
            int decimated_end(end);

            profile.clear();
            bool have_profile(false);
            bool downsample(mip >= 2);

            if (downsample && _loader->HasMip(2) && !Stokes::IsComputed(stokes_index)) { // Use a mipmap dataset to return downsampled data
                while (!_loader->HasMip(mip)) {
                    mip /= 2;
                }

                // Select the bounds of data to downsample so that it contains the requested row or column
                CARTA::ImageBounds bounds;

                if (is_x_profile) {
                    bounds.set_x_min(start);
                    bounds.set_x_max(end);
                    int y_floor = std::floor((float)y / mip) * mip;
                    bounds.set_y_min(y_floor);
                    bounds.set_y_max(y_floor + mip);
                } else if (is_y_profile) {
                    int x_floor = std::floor((float)x / mip) * mip;
                    bounds.set_x_min(x_floor);
                    bounds.set_x_max(x_floor + mip);
                    bounds.set_y_min(start);
                    bounds.set_y_max(end);
                }

                have_profile = _loader->GetDownsampledRasterData(profile, current_z, stokes_index, bounds, mip);
            } else {
                if (downsample) { // Round the endpoints if we're going to decimate
                    // These values will be used to resize the decimated data
                    decimated_start = std::ceil((float)start / (mip * 2)) * 2;
                    decimated_end = std::ceil((float)end / (mip * 2)) * 2;

                    // These values will be used to fetch the data to decimate
                    start = decimated_start * mip;
                    end = decimated_end * mip;
                    end = is_x_profile ? std::min(end, _dims.width) : std::min(end, _dims.height);
                    start = std::min(start, end);
                }

                if (is_current_stokes) {
                    // Use image cache to return full resolution data or prepare data for decimation
                    // First try full channel cache
                    if (auto channel_data = _image_cache->GetChannel(current_z, current_stokes)) {
                        profile.reserve(end - start);
                        if (is_x_profile) {
                            auto x_start = y * _dims.width;
                            for (unsigned int j = start; j < end; ++j) {
                                auto idx = x_start + j;
                                profile.push_back(channel_data[idx]);
                            }
                        } else if (is_y_profile) {
                            for (unsigned int j = start; j < end; ++j) {
                                auto idx = (j * _dims.width) + x;
                                profile.push_back(channel_data[idx]);
                            }
                        }
                        have_profile = true;
                    } else { // Then try full-resolution tiles
                        profile.resize(end - start);
                        bool have_tiles(true);

                        if (is_x_profile) {
                            int tile_y = tile_index(y);
                            std::unique_lock<std::mutex> ignore_interrupt(_ignore_interrupt_X_mutex, std::try_to_lock);

                            for (int tile_x = tile_index(start); tile_x <= tile_index(end - 1); tile_x += TILE_SIZE) {
                                // The cursor has moved outside this chunk row
                                if (is_cursor && !ignore_interrupt && !same_chunk(std::round(Cursor().y), tile_y)) {
                                    return have_profile;
                                }
                                auto tile = _image_cache->GetTile(current_z, current_stokes, 1, tile_x, tile_y);
                                if (!tile) {
                                    have_tiles = false;
                                    break;
                                }
                                auto tile_width = tile_size(tile_x, _dims.width);
                                auto tile_height = tile_size(tile_y, _dims.height);

                                // copy contiguous row
                                auto y_offset = tile->begin() + tile_width * (y - tile_y);
                                auto tile_start = y_offset + max(start - tile_x, 0);
                                auto tile_end = y_offset + min(end - tile_x, tile_width);
                                auto profile_start = profile.begin() + max(tile_x - start, 0);
                                std::copy(tile_start, tile_end, profile_start);
                            }

                            have_profile = have_tiles;
                        } else if (is_y_profile) {
                            int tile_x = tile_index(x);
                            std::unique_lock<std::mutex> ignore_interrupt(_ignore_interrupt_Y_mutex, std::try_to_lock);

                            for (int tile_y = tile_index(start); tile_y <= tile_index(end - 1); tile_y += TILE_SIZE) {
                                // The cursor has moved outside this chunk column
                                if (is_cursor && !ignore_interrupt && !same_chunk(std::round(Cursor().x), tile_x)) {
                                    return have_profile;
                                }
                                auto tile = _image_cache->GetTile(current_z, current_stokes, 1, tile_x, tile_y);
                                if (!tile) {
                                    have_tiles = false;
                                    break;
                                }
                                auto tile_width = tile_size(tile_x, _dims.width);
                                auto tile_height = tile_size(tile_y, _dims.height);

                                // copy non-contiguous column

                                auto tile_start = max(start - tile_y, 0);
                                auto tile_end = min(end - tile_y, tile_height);
                                auto profile_start = max(tile_y - start, 0);

                                for (int j = tile_start; j < tile_end; j++) {
                                    profile[profile_start + j - tile_start] = (*tile)[(j * tile_width) + (x - tile_x)];
                                }
                            }
                            have_profile = have_tiles;
                        }
                    }
                }

                if (!have_profile) { // Required stokes is not the current stokes, or the data is not in the cache
                    // TODO computed current stokes is covered by the tile cache above
                    // TODO all of this should be refactored further; it's a special case of fetching raster data, except that the
                    // downsampling is 1D
                    StokesSlicer stokes_slicer;
                    if (is_x_profile) {
                        stokes_slicer = GetImageSlicer(AxisRange(start, end - 1), AxisRange(y), AxisRange(current_z), stokes_index);
                    } else if (is_y_profile) {
                        stokes_slicer = GetImageSlicer(AxisRange(x), AxisRange(start, end - 1), AxisRange(current_z), stokes_index);
                    }

                    profile.resize(stokes_slicer.slicer.length().product());
                    // explicitly bypassing cache here because cache is handled above; this needs refactoring so that we aren't assuming a
                    // single-channel cache
                    have_profile = _loader->GetSlice(stokes_slicer, profile.data());
                }
            }

            // decimate the profile in-place, attempting to preserve order
            if (have_profile && downsample && !_loader->HasMip(2)) {
                for (size_t i = 0; i < profile.size(); i += mip * 2) {
                    float min_pix = std::numeric_limits<float>::max();
                    float max_pix = std::numeric_limits<float>::lowest();
                    int min_pos(-1), max_pos(-1), idx(0);

                    auto get_minmax = [&](const float& value) {
                        if (!std::isnan(value)) {
                            if (value < min_pix) {
                                min_pix = value;
                                min_pos = idx;
                            }
                            if (value > max_pix) {
                                max_pix = value;
                                max_pos = idx;
                            }
                        }
                        ++idx;
                    };

                    std::for_each(profile.begin() + i, std::min(profile.begin() + i + mip * 2, profile.end()), get_minmax);

                    if (min_pos > -1 && max_pos > -1) {
                        if (min_pos < max_pos) {
                            profile[i / mip] = min_pix;
                            profile[i / mip + 1] = max_pix;
                        } else {
                            profile[i / mip] = max_pix;
                            profile[i / mip + 1] = min_pix;
                        }
                    } else if (min_pos > -1) {
                        profile[i / mip] = profile[i / mip + 1] = min_pix;
                    } else if (max_pos > -1) {
                        profile[i / mip] = profile[i / mip + 1] = max_pix;
                    } else {
                        profile[i / mip] = profile[i / mip + 1] = FLOAT_NAN;
                    }
                }
                profile.resize(decimated_end - decimated_start); // shrink the profile to the downsampled size
            }

            if (have_profile) {
                // add SpatialProfile to message
                // Should these be set to the rounded endpoints if the data is downsampled or decimated?
                Message::AddProfile(spatial_profile_message, requested_start, requested_end, profile, coordinate, mip);
            }
        }

        // Fill the spatial profile data with respect to the stokes in a vector
        spatial_profile_messages.emplace_back(spatial_profile_message);
    }

    spdlog::performance("Fill spatial profile in {:.3f} ms", t.Elapsed().ms());

    return true;
}

// ****************************************************
// Spectral Requirements and Data
bool Frame::SetSpectralRequirements(int region_id, const std::vector<CARTA::SetSpectralRequirements_SpectralConfig>& configs) {
    if (region_id != CURSOR_REGION_ID) {
        return false;
    }

    std::vector<SpectralConfig> spectral_configs;
    for (auto& config : configs) {
        std::string coordinate(config.coordinate());
        std::vector<CARTA::StatsType> stats;
        for (int i = 0; i < config.stats_types_size(); ++i) {
            stats.push_back(config.stats_types(i));
        }
        SpectralConfig spectral_config(coordinate, stats);
        spectral_configs.push_back(spectral_config);
    }

    // Set cursor spectral config
    std::lock_guard<std::mutex> guard(_spectral_mutex);
    _cursor_spectral_configs = spectral_configs;
    return true;
}

bool Frame::FillSpectralProfileData(std::function<void(CARTA::SpectralProfileData profile_data)> cb, int region_id, bool stokes_changed) {
    // Send cursor profile data incrementally using callback cb
    // If fixed stokes requirement and stokes changed, do not send that profile
    if (region_id != CURSOR_REGION_ID) {
        return false;
    }

    // No z axis
    if (_axes.z < 0) {
        return false;
    }

    // No spectral profile requirements
    std::unique_lock<std::mutex> ulock(_spectral_mutex);
    auto current_configs = _cursor_spectral_configs;
    ulock.unlock();
    if (current_configs.empty()) {
        return false;
    }

    // This can wait for a channel to load, so do it before the lock that delays closing the file
    const int current_stokes = CurrentStokes();

    std::shared_lock lock(GetActiveTaskMutex());

    PointXy start_cursor = Cursor(); // if cursor changes, cancel profiles

    Timer t;

    for (auto& config : current_configs) {
        if (!(Cursor() == start_cursor) || !IsConnected()) {
            // cursor changed or file closed, cancel profiles
            return false;
        }
        if (!HasSpectralConfig(config)) {
            // requirements changed
            return false;
        }

        std::string coordinate(config.coordinate);
        if ((coordinate != "z") && stokes_changed) {
            continue; // do not send fixed stokes profile when stokes changes
        }

        // Send spectral profile data if cursor inside image
        if (start_cursor.InImage(_dims.width, _dims.height)) {
            int stokes;
            if (!GetStokesTypeIndex(coordinate, stokes, current_stokes)) {
                continue;
            }

            std::vector<float> spectral_data;
            int xy_count(1);
            if (!Stokes::IsComputed(stokes) &&
                _loader->GetCursorSpectralData(spectral_data, stokes, (start_cursor.x + 0.5), xy_count, (start_cursor.y + 0.5), xy_count)) {
                // Send final profile message with loader data
                auto profile_message = Message::SpectralProfileData(current_stokes, 1.0);
                Message::AddProfile(profile_message, config.coordinate, config.all_stats[0], spectral_data);

                cb(profile_message);
            } else {
                // Send image slices
                // Set up slicer
                int x_index, y_index;
                start_cursor.ToIndex(x_index, y_index);
                casacore::IPosition start(_image_shape.size());
                start(0) = x_index;
                start(1) = y_index;
                start(_axes.z) = 0;
                if (_axes.stokes >= 0) {
                    start(_axes.stokes) = stokes;
                }
                casacore::IPosition count(_image_shape.size(), 1); // will adjust count for z axis
                size_t end_channel(0);

                // Send incremental spectral profile when reach delta z or delta time
                size_t delta_z = INIT_DELTA_Z;                         // the increment of channels for each slice (to be adjusted)
                size_t dt_slice_target = TARGET_DELTA_TIME;            // target time elapse for each slice, in milliseconds
                size_t dt_partial_update = TARGET_PARTIAL_CURSOR_TIME; // time increment to send an update
                size_t profile_size = Depth();                         // profile vector size
                spectral_data.resize(profile_size, FLOAT_NAN);
                float progress(0.0);

                auto t_start_profile = std::chrono::high_resolution_clock::now();

                while (progress < 1.0) {
                    // start timer for slice
                    auto t_start_slice = std::chrono::high_resolution_clock::now();

                    // Slice image to get next delta_z (not to exceed depth in image)
                    size_t nz = (start(_axes.z) + delta_z < profile_size ? delta_z : profile_size - start(_axes.z));
                    count(_axes.z) = nz;
                    casacore::Slicer slicer(start, count);
                    const auto N = slicer.length().product();
                    std::unique_ptr<float[]> buffer(new float[N]);
                    end_channel = start(_axes.z) + nz - 1;
                    auto stokes_slicer =
                        GetImageSlicer(AxisRange(x_index), AxisRange(y_index), AxisRange(start(_axes.z), end_channel), stokes);
                    if (!_loader->GetSlice(stokes_slicer, buffer.get())) {
                        return false;
                    }
                    // copy buffer to spectral_data
                    memcpy(&spectral_data[start(_axes.z)], buffer.get(), nz * sizeof(float));
                    // update start z and determine progress
                    start(_axes.z) += nz;
                    progress = (float)start(_axes.z) / profile_size;

                    // get the time elapse for this slice
                    auto t_end_slice = std::chrono::high_resolution_clock::now();
                    auto dt_slice = std::chrono::duration<double, std::milli>(t_end_slice - t_start_slice).count();
                    auto dt_profile = std::chrono::duration<double, std::milli>(t_end_slice - t_start_profile).count();

                    // adjust delta z per slice according to the time elapse,
                    // to achieve target elapsed time per slice TARGET_DELTA_TIME (used to check for cancel)
                    if (delta_z == INIT_DELTA_Z) {
                        delta_z *= dt_slice_target / dt_slice;
                        if (delta_z < 1) {
                            delta_z = 1;
                        }
                        if (delta_z > profile_size) {
                            delta_z = profile_size;
                        }
                    }

                    // Check for cancel before sending
                    if (!(Cursor() == start_cursor) || !IsConnected()) { // cursor changed or file closed, cancel all profiles
                        return false;
                    }
                    if (!HasSpectralConfig(config)) {
                        // requirements changed, cancel this profile
                        break;
                    }

                    if (progress >= 1.0) {
                        // send final profile message
                        auto profile_message = Message::SpectralProfileData(current_stokes, 1.0);
                        Message::AddProfile(profile_message, config.coordinate, config.all_stats[0], spectral_data);

                        cb(profile_message);
                    } else if (dt_profile > dt_partial_update) {
                        // reset profile timer and send partial profile message
                        t_start_profile = t_end_slice;

                        auto profile_message = Message::SpectralProfileData(current_stokes, progress);
                        Message::AddProfile(profile_message, config.coordinate, config.all_stats[0], spectral_data);

                        cb(profile_message);
                    }
                }
            }
        }
    }

    spdlog::performance("Fill cursor spectral profile in {:.3f} ms", t.Elapsed().ms());

    return true;
}

bool Frame::HasSpectralConfig(const SpectralConfig& config) {
    // Check if requirement is still set.
    // Currently can only set stokes for cursor, do not check stats type
    std::vector<SpectralConfig> current_configs;
    std::unique_lock<std::mutex> ulock(_spectral_mutex);
    current_configs.insert(current_configs.begin(), _cursor_spectral_configs.begin(), _cursor_spectral_configs.end());
    ulock.unlock();
    for (auto& current_config : current_configs) {
        if (current_config.coordinate == config.coordinate) {
            return true;
        }
    }
    return false;
}

// ****************************************************
// Region/Slicer Support (Frame manages image mutex)

bool Frame::GetImageRegion(int file_id, const AxisRange& z_range, int stokes, StokesRegion& stokes_region) {
    if (!CheckZ(z_range.from) || !CheckZ(z_range.to) || !CheckStokes(stokes)) {
        return false;
    }
    try {
        StokesSlicer stokes_slicer = GetImageSlicer(z_range, stokes);
        stokes_region.stokes_source = stokes_slicer.stokes_source;
        casacore::LCSlicer lcslicer(GetLoaderSlicer(stokes_slicer));
        casacore::ImageRegion image_region(lcslicer);
        stokes_region.image_region = image_region;
        return true;
    } catch (casacore::AipsError error) {
        spdlog::error("Error converting full region to file {}: {}", file_id, error.getMesg());
        return false;
    }
}

casacore::IPosition Frame::GetRegionShape(const StokesRegion& stokes_region) {
    // Returns image shape with a region applied
    auto coord_sys = CoordinateSystem(stokes_region.stokes_source);
    casacore::LatticeRegion lattice_region =
        stokes_region.image_region.toLatticeRegion(*coord_sys.get(), ImageShape(stokes_region.stokes_source));
    return lattice_region.shape();
}

bool Frame::GetRegionSubImage(const StokesRegion& stokes_region, casacore::SubImage<float>& sub_image) {
    return _loader->GetSubImage(stokes_region, sub_image);
}

bool Frame::GetSlicerSubImage(const StokesSlicer& stokes_slicer, casacore::SubImage<float>& sub_image) {
    return _loader->GetSubImage(stokes_slicer, sub_image);
}

bool Frame::GetRegionData(const StokesRegion& stokes_region, std::vector<float>& data, bool report_performance) {
    // Get image data with a region applied
    Timer t;
    std::vector<bool> region_mask;

    try {
        // Slice cached image data using LCRegion bounding box
        casacore::Slicer bounding_box = stokes_region.image_region.asLCRegion().boundingBox();
        StokesSlicer stokes_slicer(stokes_region.stokes_source, bounding_box);

        // Only trying the cache here, because the next section handles the loader
        auto& source = stokes_region.stokes_source;
        if (source.z_range.from == source.z_range.to && _image_cache->HasChannel(source.z_range.from, source.stokes)) {
            data.resize(bounding_box.length().product());
        } else {
            data.clear();
        }
        if (!data.empty() && _image_cache->GetSlice(stokes_slicer, data.data())) {
            // Next get the LCRegion as a mask (LCRegion is a Lattice<bool>)
            casacore::Array<bool> tmpmask = stokes_region.image_region.asLCRegion().get();
            region_mask = tmpmask.tovector();
        } else {
            data.clear();
        }
    } catch (const casacore::AipsError& err) {
        // ImageRegion underlying region was not LCRegion
        data.clear();
    } catch (const std::bad_alloc&) {
        spdlog::error("Not enough memory for the region data.");
        data.clear();
        return false;
    }

    // TODO some or all of this should be moved into the loader
    if (data.empty()) {
        // Apply region to image to get SubImage data
        // Declared before the SubImage, which must be destroyed under the lock: its destructor can call the HDF5 library
        auto image_lock = _loader->GetImageLock();
        casacore::SubImage<float> sub_image;
        bool subimage_ok = _loader->UnlockedGetSubImage(stokes_region, sub_image);

        if (!subimage_ok) {
            return false;
        }

        casacore::IPosition subimage_shape = sub_image.shape();
        if (subimage_shape.empty()) {
            return false;
        }

        try {
            casacore::IPosition start(subimage_shape.size(), 0);
            casacore::IPosition count(subimage_shape);
            casacore::Slicer slicer(start, count); // entire subimage
            bool is_computed_stokes(!stokes_region.stokes_source.IsOriginalImage());

            // Get image data and mask
            if (_loader->IsGenerated() || is_computed_stokes) { // For the image in memory
                casacore::Array<float> tmpdata;
                sub_image.doGetSlice(tmpdata, slicer);
                data = tmpdata.tovector();
            } else {
                data.resize(subimage_shape.product()); // must size correctly before sharing
                casacore::Array<float> tmpdata(subimage_shape, data.data(), casacore::StorageInitPolicy::SHARE);
                sub_image.doGetSlice(tmpdata, slicer);
            }

            // Get mask that defines region in subimage bounding box
            casacore::Array<bool> tmpmask;
            sub_image.doGetMaskSlice(tmpmask, slicer);
            region_mask = tmpmask.tovector();
        } catch (const casacore::AipsError& err) {
            data.clear();
            return false;
        } catch (const std::bad_alloc&) {
            spdlog::error("Not enough memory for the region data.");
            data.clear();
            return false;
        }
    }

    // Apply mask to data
    for (size_t i = 0; i < data.size(); ++i) {
        if (!region_mask[i]) {
            data[i] = FLOAT_NAN;
        }
    }

    if (report_performance) {
        spdlog::performance("Get region subimage data in {:.3f} ms", t.Elapsed().ms());
    }

    return true;
}

bool Frame::GetRegionStats(const StokesRegion& stokes_region, const std::vector<CARTA::StatsType>& required_stats, bool per_z,
    std::map<CARTA::StatsType, std::vector<double>>& stats_values) {
    // Get stats for image data with a region applied
    // TODO in future we should refactor this component, and pass in the loader instead
    // Declared before the SubImage, which must be destroyed under the lock: its destructor can call the HDF5 library
    auto image_lock = _loader->GetImageLock();
    casacore::SubImage<float> sub_image;
    bool subimage_ok = _loader->UnlockedGetSubImage(stokes_region, sub_image);
    _loader->UnlockedCloseImageIfUpdated();

    if (subimage_ok) {
        return CalcStatsValues(stats_values, required_stats, sub_image, per_z);
    }

    return subimage_ok;
}

bool Frame::GetSlicerStats(const StokesSlicer& stokes_slicer, std::vector<CARTA::StatsType>& required_stats, bool per_z,
    std::map<CARTA::StatsType, std::vector<double>>& stats_values) {
    // Get stats for image data with a slicer applied
    // TODO in future we should refactor this component, and pass in the loader instead
    // Declared before the SubImage, which must be destroyed under the lock: its destructor can call the HDF5 library
    auto image_lock = _loader->GetImageLock();
    casacore::SubImage<float> sub_image;
    bool subimage_ok = _loader->UnlockedGetSubImage(stokes_slicer, sub_image);
    _loader->UnlockedCloseImageIfUpdated();

    if (subimage_ok) {
        return CalcStatsValues(stats_values, required_stats, sub_image, per_z);
    }
    return subimage_ok;
}

bool Frame::UseLoaderSpectralData(const casacore::IPosition& region_shape) {
    // Check if loader has swizzled data and more efficient than image data
    return _loader->UseRegionSpectralData(region_shape);
}

bool Frame::GetLoaderPointSpectralData(std::vector<float>& profile, int stokes, CARTA::Point& point) {
    return _loader->GetCursorSpectralData(profile, stokes, point.x(), 1, point.y(), 1);
}

bool Frame::GetLoaderSpectralData(int region_id, const AxisRange& z_range, int stokes, const casacore::ArrayLattice<casacore::Bool>& mask,
    const casacore::IPosition& origin, std::map<CARTA::StatsType, std::vector<double>>& results, float& progress) {
    // Get spectral data from loader (add image mutex for swizzled data)
    return _loader->GetRegionSpectralData(region_id, z_range, stokes, mask, origin, results, progress);
}

void Frame::RemoveLoaderSpectralData(int region_id) {
    _loader->RemoveRegionSpectralData(region_id);
}

bool Frame::CalculateMoments(int file_id, GeneratorProgressCallback progress_callback, const StokesRegion& stokes_region,
    const CARTA::MomentRequest& moment_request, CARTA::MomentResponse& moment_response, std::vector<GeneratedImage>& collapse_results,
    RegionState region_state) {
    std::shared_lock lock(GetActiveTaskMutex());
    auto image = _loader->GetStokesImage(stokes_region.stokes_source);
    if (!image) {
        moment_response.set_success(false);
        moment_response.set_message("Cannot open the image");
        return false;
    }
    _moment_generator.reset(new MomentGenerator(GetFileName(), image));
    image.reset();
    _loader->CloseImageIfUpdated();

    if (region_state.control_points.empty()) {
        region_state.type = CARTA::RegionType::RECTANGLE;
        region_state.control_points = {Message::Point(0, 0), Message::Point(_dims.width - 1, _dims.height - 1)};
        region_state.rotation = 0.0;
    }

    if (_moment_generator) {
        int name_index(0);
        if (moment_request.keep()) {
            name_index = ++_moment_name_index;
        }

        // Must lock the image while doing moment calculations
        // TODO in future we should refactor this component, and pass in the loader instead
        auto ulock = _loader->GetImageLock();
        _moment_generator->CalculateMoments(file_id, stokes_region.image_region, _axes.z, _axes.stokes, name_index, progress_callback,
            moment_request, moment_response, collapse_results, region_state, GetStokesType(stokes_region.stokes_source.stokes));
        ulock.unlock();
    }

    return !collapse_results.empty();
}

void Frame::StopMomentCalc() {
    if (_moment_generator) {
        _moment_generator->StopCalculation();
    }
}

bool Frame::FitImage(const CARTA::FittingRequest& fitting_request, CARTA::FittingResponse& fitting_response, GeneratedImage& model_image,
    GeneratedImage& residual_image, GeneratorProgressCallback progress_callback, StokesRegion* stokes_region) {
    if (!_image_fitter) {
        _image_fitter = std::make_unique<ImageFitter>();
    }

    bool success = false;
    const ImageChannel current =
        stokes_region ? ImageChannel{stokes_region->stokes_source.z_range.from, stokes_region->stokes_source.stokes} : CurrentChannel();

    if (_image_fitter) {
        std::vector<CARTA::Beam> beams;
        double beam_size = 0;
        if (GetBeams(beams)) {
            CARTA::Beam currentBeam = beams[0];
            if (beams.size() > 1) {
                for (auto beam : beams) {
                    if (beam.channel() == current.z && beam.stokes() == current.stokes) {
                        currentBeam = beam;
                        break;
                    }
                }
            }

            if (currentBeam.major_axis() && currentBeam.minor_axis()) {
                casacore::Vector<casacore::Double> increments(CoordinateSystem()->increment());
                casacore::Vector<casacore::String> world_units = CoordinateSystem()->worldAxisUnits();
                casacore::Quantity bmaj(currentBeam.major_axis(), casacore::Unit("arcsec"));
                bmaj.convert(world_units(0));
                casacore::Quantity bmin(currentBeam.minor_axis(), casacore::Unit("arcsec"));
                bmin.convert(world_units(1));
                double bmaj_pix = fabs(bmaj.getValue() / increments(0));
                double bmin_pix = fabs(bmin.getValue() / increments(1));

                beam_size = sqrt(bmaj_pix * bmin_pix);
            }
        }

        casacore::ImageInterface<float>* image = _loader->GetImage().get();
        const string unit = image->units().getName();

        std::vector<CARTA::GaussianComponent> initial_values(
            fitting_request.initial_values().begin(), fitting_request.initial_values().end());
        std::vector<bool> fixed_params(fitting_request.fixed_params().begin(), fitting_request.fixed_params().end());

        if (stokes_region != nullptr) {
            casacore::IPosition region_shape = GetRegionShape(*stokes_region);
            spdlog::info("Creating region subimage data with shape {} x {}.", region_shape(0), region_shape(1));

            std::vector<float> region_data;
            if (!GetRegionData(*stokes_region, region_data)) {
                spdlog::error("Failed to get data in the region!");
                fitting_response.set_message("failed to get data");
                fitting_response.set_success(false);
                return false;
            }

            casacore::IPosition origin(2, 0, 0);
            casacore::IPosition region_origin = stokes_region->image_region.asLCRegion().expand(origin);

            success = _image_fitter->FitImage(region_shape(0), region_shape(1), region_data.data(), beam_size, unit, initial_values,
                fixed_params, fitting_request.offset(), fitting_request.solver(), fitting_request.create_model_image(),
                fitting_request.create_residual_image(), fitting_response, progress_callback, region_origin(0), region_origin(1));
        } else {
            if (auto channel = GetChannel(current.z, current.stokes)) {
                success = _image_fitter->FitImage(_dims.width, _dims.height, channel.get(), beam_size, unit, initial_values, fixed_params,
                    fitting_request.offset(), fitting_request.solver(), fitting_request.create_model_image(),
                    fitting_request.create_residual_image(), fitting_response, progress_callback);
            }
        }

        if (success && (fitting_request.create_model_image() || fitting_request.create_residual_image())) {
            int file_id(fitting_request.file_id());
            StokesRegion output_stokes_region;
            if (stokes_region != nullptr) {
                output_stokes_region = *stokes_region;
            } else {
                GetImageRegion(file_id, AxisRange(current.z), current.stokes, output_stokes_region);
            }
            casa::SPIIF image(_loader->GetStokesImage(output_stokes_region.stokes_source));
            success = _image_fitter->GetGeneratedImages(
                image, output_stokes_region.image_region, GetFileName(), model_image, residual_image, fitting_response);
        }
    }

    return success;
}

void Frame::StopFitting() {
    spdlog::debug("Cancelling image fitting.");
    if (_image_fitter) {
        _image_fitter->StopFitting();
    }
}

// Export modified image to file, for changed range of channels/stokes and chopped region
// Input root_folder as target path
// Input save_file_msg as requesting parameters
// Input save_file_ack as responding message to frontend
// Input region as std::shared_ptr<Region> of information of target region
// Return void
void Frame::SaveFile(const std::string& root_folder, const CARTA::SaveFile& save_file_msg, CARTA::SaveFileAck& save_file_ack,
    std::shared_ptr<Region> region) {
    // Input file info
    std::string in_file = GetFileName();

    // Output file info
    fs::path output_filename(save_file_msg.output_file_name());
    fs::path directory(save_file_msg.output_file_directory());
    CARTA::FileType output_file_type(save_file_msg.output_file_type());
    bool overwrite(save_file_msg.overwrite());

    // Set response message
    int file_id(save_file_msg.file_id());
    save_file_ack.set_file_id(file_id);
    std::string message;

    if (output_filename.empty()) {
        message = "Cannot save image with no filename.";
        save_file_ack.set_success(false);
        save_file_ack.set_message(message);
        return;
    }

    // Get the full name of the output image. As with other paths from the frontend, a leading / is the top-level folder.
    fs::path top_path = fs::absolute(root_folder);
    output_filename = GetPathInFolder((top_path / directory.relative_path() / output_filename.relative_path()).string(), top_path.string());

    if (output_filename.empty()) {
        save_file_ack.set_success(false);
        save_file_ack.set_message("Cannot save image: forbidden path.");
        return;
    }

    if (fs::exists(output_filename)) {
        if (output_filename.string() == in_file) {
            message = "Cannot overwrite the source image.";
        } else if (fs::is_other(output_filename)) {
            // Not a file, directory, or symlink
            message = "Cannot overwrite existing path: not a file or directory.";
        } else if (CasacoreImageType(output_filename.string()) == casacore::ImageOpener::UNKNOWN) {
            // Not an image
            if (fs::is_directory(output_filename)) {
                // Never overwrite directory
                message = "Cannot overwrite existing directory.";
            } else if (!overwrite) {
                // Only overwrite file or symlink with confirmation
                message = "Cannot overwrite existing file or symlink.";
                save_file_ack.set_overwrite_confirmation_required(true);
            }
        } else if (!overwrite) {
            // Only overwrite image with confirmation
            message = "Cannot overwrite existing image.";
            save_file_ack.set_overwrite_confirmation_required(true);
        }

        if (!message.empty()) {
            save_file_ack.set_success(false);
            save_file_ack.set_message(message);
            return;
        }
    }

    double rest_freq(save_file_msg.rest_freq());
    bool change_rest_freq = !std::isnan(rest_freq);

    // Try to save file from loader (for entire LEL image in CASA format only)
    if (!region && !change_rest_freq) {
        auto image_lock = _loader->GetImageLock();
        if (_loader->SaveFile(output_file_type, output_filename.string(), message)) {
            save_file_ack.set_success(true);
            return;
        }
    }

    auto image_shape = ImageShape();
    std::shared_ptr<casacore::LCRegion> image_region;
    casacore::IPosition region_shape;

    if (region) {
        image_region = region->GetLCRegion(file_id, CoordinateSystem(), ImageShape());

        if (!image_region) {
            save_file_ack.set_success(false);
            save_file_ack.set_message("The selected region is entirely outside the image.");
            return;
        }

        region_shape = image_region->shape();
    }

    // TODO in future we should move saving functionality to a subcomponent, and pass in the loader instead
    // Lock the image until the file is saved and the SubImage is destroyed, because creating, copying and destroying it use the image
    auto image_lock = _loader->GetImageLock();

    // Begin with entire image
    casacore::ImageInterface<float>* image = _loader->GetImage().get();

    // Modify image to export
    casacore::SubImage<float> sub_image;
    std::unique_ptr<casacore::ImageInterface<float>> cloned_image;

    //// Todo: support saving computed stokes images
    if (image_shape.size() == 2) {
        if (region && _loader->UnlockedGetSubImage(StokesRegion(StokesSource(), ImageRegion(image_region->cloneRegion())), sub_image)) {
            cloned_image.reset(sub_image.cloneII());
            image = cloned_image.get();
            _loader->UnlockedCloseImageIfUpdated();
        }
    } else if (image_shape.size() > 2 && image_shape.size() < 5) {
        try {
            if (region) {
                auto latt_region_holder = LattRegionHolder(image_region->cloneRegion());
                auto slice_sub_image = GetExportRegionSlicer(save_file_msg, image_shape, region_shape, latt_region_holder);

                _loader->UnlockedGetSubImage(slice_sub_image, latt_region_holder, sub_image);
            } else {
                auto slice_sub_image = GetExportImageSlicer(save_file_msg, image_shape);
                _loader->UnlockedGetSubImage(StokesSlicer(StokesSource(), slice_sub_image), sub_image);
            }

            // If keep degenerated axes
            if (save_file_msg.keep_degenerate()) {
                cloned_image.reset(sub_image.cloneII());
            } else {
                cloned_image.reset(casacore::SubImage<float>(sub_image, casacore::AxesSpecifier(false), true).cloneII());
            }
            image = cloned_image.get();
        } catch (const casacore::AipsError& error) {
            message = error.getMesg();
            save_file_ack.set_success(false);
            save_file_ack.set_message(message);
            return;
        }
    } else {
        return;
    }

    if (change_rest_freq) {
        casacore::CoordinateSystem coord_sys = image->coordinates();
        casacore::String error_msg("");
        if (coord_sys.setRestFrequency(error_msg, casacore::Quantity(rest_freq, casacore::Unit("Hz")))) {
            if (!image->setCoordinateInfo(coord_sys)) {
                spdlog::warn("Failed to set new rest freq; using header rest freq instead: {}", error_msg);
            }
        }
    }

    // Export image data to file
    bool success(false);
    try {
        switch (output_file_type) {
            case CARTA::FileType::CASA:
                success = ExportCASAImage(*image, output_filename, message);
                break;
            case CARTA::FileType::FITS:
                success = ExportFITSImage(*image, output_filename, message);
                break;
            default:
                message = fmt::format("Could not export file. Unknown file type {}.", FileTypeString[output_file_type]);
                break;
        }

        if (success) {
            spdlog::info("Exported a {} file \'{}\'.", FileTypeString[output_file_type], output_filename.string());
        }
    } catch (const casacore::AipsError& error) {
        message += error.getMesg();
        save_file_ack.set_success(false);
        save_file_ack.set_message(message);
        return;
    }

    // Remove the root folder from the ack message
    if (!root_folder.empty()) {
        std::size_t found = message.find(root_folder);
        if (found != std::string::npos) {
            message.replace(found, root_folder.size(), "");
        }
    }

    save_file_ack.set_success(success);
    save_file_ack.set_message(message);
}

// Export FileLoader::ImageRef image to CASA file
// Input casacore::ImageInterface<casacore::Float> image as source data
// Input output_filename as file path
// Input message as a return message, which may contain error message
// Return a bool if this functionality success
bool Frame::ExportCASAImage(casacore::ImageInterface<casacore::Float>& image, fs::path output_filename, std::string& message) {
    bool success(false);

    // Remove the old image file if it has a same file name
    std::error_code error_code;
    if (fs::exists(output_filename, error_code)) {
        fs::remove_all(output_filename);
    }

    // Get a copy of all pixel data
    casacore::IPosition start(image.shape().size(), 0);
    casacore::IPosition count(image.shape());
    casacore::Slicer slice(start, count);
    casacore::Array<casacore::Float> temp_array;
    image.doGetSlice(temp_array, slice);

    // Construct a new CASA image
    try {
        auto out_image =
            std::make_unique<casacore::PagedImage<casacore::Float>>(image.shape(), image.coordinates(), output_filename.string());
        out_image->setMiscInfo(image.miscInfo());
        out_image->setImageInfo(image.imageInfo());
        out_image->appendLog(image.logger());
        out_image->setUnits(image.units());
        out_image->putSlice(temp_array, start);

        // Create the mask for region
        if (image.hasPixelMask()) {
            casacore::Array<casacore::Bool> image_mask;
            image.getMaskSlice(image_mask, slice);
            out_image->makeMask("mask0", true, true);
            casacore::Lattice<casacore::Bool>& out_image_mask = out_image->pixelMask();
            out_image_mask.putSlice(image_mask, start);
        }
        success = true;
    } catch (casacore::AipsError error) {
        message = error.getMesg();
    }

    return success;
}

// Export FileLoader::ImageRef image to FITS file
// Input casacore::ImageInterface<casacore::Float> image as source data
// Input output_filename as file path
// Input message as a return message, which may contain error message
// Return a bool if this functionality success
bool Frame::ExportFITSImage(casacore::ImageInterface<casacore::Float>& image, fs::path output_filename, std::string& message) {
    // cfitsio reads "name(template)" and "name[compression]" in the name of a new file
    if (output_filename.string().find_first_of("([") != std::string::npos) {
        message = "FITS file paths cannot contain ( or [.";
        return false;
    }

    bool success = false;
    bool prefer_velocity;
    bool optical_velocity;
    bool prefer_wavelength;
    bool air_wavelength;
    GetSpectralCoordPreferences(&image, prefer_velocity, optical_velocity, prefer_wavelength, air_wavelength);

    casacore::String error_string;
    casacore::String origin_string;
    bool allow_overwrite(true);
    bool degenerate_last(false);
    bool verbose(true);
    bool stokes_last(false);
    bool history(true);
    const int bit_pix(-32);
    const float min_pix(1.0);
    const float max_pix(-1.0);
    if (casacore::ImageFITSConverter::ImageToFITS(error_string, image, output_filename.string(), 64, prefer_velocity, optical_velocity,
            bit_pix, min_pix, max_pix, allow_overwrite, degenerate_last, verbose, stokes_last, prefer_wavelength, air_wavelength,
            origin_string, history)) {
        success = true;
    } else {
        message = error_string;
    }
    return success;
}

// Validate channels & stokes, if it starts from 0 and ends in the maximum range
// Output channels as [channels_start, channels_end, channels_stride], default [0, channels_number, 1]
// Output stokes as [stokes_start, stokes_end, stokes_stride], default [0, stokes_number, 1]
// Input save_file_msg as the parameters from the request, which gives input range
// Return void
void Frame::ValidateChannelStokes(std::vector<int>& channels, std::vector<int>& stokes, const CARTA::SaveFile& save_file_msg) {
    // Default for channels
    int channels_max = _dims.depth;
    int channels_start = 0;
    int channels_stride = 1;
    int channels_end = channels_max - 1;
    int channels_length = channels_max;
    // Clamp channels range
    if (save_file_msg.channels().size() > 0) {
        channels_start = std::min(std::max(save_file_msg.channels(0), 0), channels_max - 1);
        channels_end = std::min(std::max(save_file_msg.channels(1), channels_start), channels_max - 1);
    }

    // Default for stokes
    int stokes_max = _dims.num_stokes;
    int stokes_start = 0;
    int stokes_stride = 1;
    int stokes_end = stokes_max - 1;
    int stokes_length = stokes_max;
    // Clamp stokes range
    if (save_file_msg.stokes().size() > 0) {
        stokes_start = std::min(std::max(save_file_msg.stokes(0), 0), stokes_max - 1);
        stokes_end = std::min(std::max(save_file_msg.stokes(1), stokes_start), stokes_max - 1);
        stokes_stride = std::round(std::min(std::max(save_file_msg.stokes(2), 1), stokes_max - stokes_start));
    }

    // Ouput results
    channels.push_back(channels_start);
    channels.push_back(channels_end);
    channels.push_back(channels_stride);
    stokes.push_back(stokes_start);
    stokes.push_back(stokes_end);
    stokes.push_back(stokes_stride);
}

// Calculate Slicer for a given image with modified channels/stokes
// Input save_file_msg as the parameters from the request, which gives input range
// Input image_shape as casacore::IPosition of source image
// Return casacore::Slicer(start, end, stride) for apply subImage()
casacore::Slicer Frame::GetExportImageSlicer(const CARTA::SaveFile& save_file_msg, casacore::IPosition image_shape) {
    auto channels = std::vector<int>();
    auto stokes = std::vector<int>();
    ValidateChannelStokes(channels, stokes, save_file_msg);

    casacore::IPosition start;
    casacore::IPosition end;
    casacore::IPosition stride;
    switch (image_shape.size()) {
        // 3 dimensional cube image
        case 3:
            if (_axes.z == 2) {
                // Channels present
                start = casacore::IPosition(3, 0, 0, channels[0]);
                end = casacore::IPosition(3, image_shape[0] - 1, image_shape[1] - 1, channels[1]);
                stride = casacore::IPosition(3, 1, 1, channels[2]);
            } else {
                // Stokes present
                start = casacore::IPosition(3, 0, 0, stokes[0]);
                end = casacore::IPosition(3, image_shape[0] - 1, image_shape[1] - 1, stokes[1]);
                stride = casacore::IPosition(3, 1, 1, stokes[2]);
            }
            break;
        // 4 dimensional cube image
        case 4:
            if (_axes.z == 2) {
                // Channels present before stokes
                start = casacore::IPosition(4, 0, 0, channels[0], stokes[0]);
                end = casacore::IPosition(4, image_shape[0] - 1, image_shape[1] - 1, channels[1], stokes[1]);
                stride = casacore::IPosition(4, 1, 1, channels[2], stokes[2]);
            } else {
                // Channels present after stokes
                start = casacore::IPosition(4, 0, 0, stokes[0], channels[0]);
                end = casacore::IPosition(4, image_shape[0] - 1, image_shape[1] - 1, stokes[1], channels[1]);
                stride = casacore::IPosition(4, 1, 1, stokes[2], channels[2]);
            }
            break;
        default:
            break;
    }
    return casacore::Slicer(start, end, stride, casacore::Slicer::endIsLast);
}

// Calculate Slicer/LattRegionHolder for a given region with modified channels/stokes
// Input save_file_msg as the parameters from the request, which gives input range
// Input image_shape as casacore::IPosition of source image
// Input region_shape as casacore::IPosition of target region
// Input image_region as casacore::LCRegion of infomation of target region to chop
// Input latt_region_holder as casacore::LattRegionHolder of target LCRegion (or will throw exception)
// Output latt_region_holder modified if dimension of region does not match the source image
// Return casacore::Slicer(start, end, stride) for apply subImage()
casacore::Slicer Frame::GetExportRegionSlicer(const CARTA::SaveFile& save_file_msg, casacore::IPosition image_shape,
    casacore::IPosition region_shape, casacore::LattRegionHolder& latt_region_holder) {
    auto channels = std::vector<int>();
    auto stokes = std::vector<int>();
    ValidateChannelStokes(channels, stokes, save_file_msg);

    casacore::IPosition start;
    casacore::IPosition end;
    casacore::IPosition stride;

    switch (image_shape.size()) {
        // 3 dimensional cube image
        case 3:
            if (_axes.z == 2) {
                // Channels present
                start = casacore::IPosition(3, 0, 0, channels[0]);
                end = casacore::IPosition(3, region_shape[0] - 1, region_shape[1] - 1, channels[1]);
                stride = casacore::IPosition(3, 1, 1, channels[2]);
                if (region_shape.size() < image_shape.size()) {
                    auto region_ext = casacore::LCExtension(*latt_region_holder.asLCRegionPtr(), casacore::IPosition(1, 2),
                        casacore::LCBox(
                            casacore::IPosition(1, 0), casacore::IPosition(1, image_shape[2]), casacore::IPosition(1, image_shape[2])));
                    latt_region_holder = LattRegionHolder(region_ext);
                }
            } else {
                // Stokes present
                start = casacore::IPosition(3, 0, 0, stokes[0]);
                end = casacore::IPosition(3, region_shape[0] - 1, region_shape[1] - 1, stokes[1]);
                stride = casacore::IPosition(3, 1, 1, stokes[2]);
                if (region_shape.size() < image_shape.size()) {
                    auto region_ext = casacore::LCExtension(*latt_region_holder.asLCRegionPtr(), casacore::IPosition(1, 2),
                        casacore::LCBox(
                            casacore::IPosition(1, 0), casacore::IPosition(1, image_shape[3]), casacore::IPosition(1, image_shape[3])));
                    latt_region_holder = LattRegionHolder(region_ext);
                }
            }
            break;
        // 4 dimensional cube image
        case 4:
            if (_axes.z == 2) {
                // Channels present before stokes
                start = casacore::IPosition(4, 0, 0, channels[0], stokes[0]);
                end = casacore::IPosition(4, region_shape[0] - 1, region_shape[1] - 1, channels[1], stokes[1]);
                stride = casacore::IPosition(4, 1, 1, channels[2], stokes[2]);
                if (region_shape.size() < image_shape.size()) {
                    auto region_ext = casacore::LCExtension(*latt_region_holder.asLCRegionPtr(), casacore::IPosition(2, 2, 3),
                        casacore::LCBox(casacore::IPosition(2, 0, 0), casacore::IPosition(2, image_shape[2], image_shape[3]),
                            casacore::IPosition(2, image_shape[2], image_shape[3])));
                    latt_region_holder = LattRegionHolder(region_ext);
                }
            } else {
                // Channels present after stokes
                start = casacore::IPosition(4, 0, 0, stokes[0], channels[0]);
                end = casacore::IPosition(4, region_shape[0] - 1, region_shape[1] - 1, stokes[1], channels[1]);
                stride = casacore::IPosition(4, 1, 1, stokes[2], channels[2]);
                if (region_shape.size() < image_shape.size()) {
                    auto region_ext = casacore::LCExtension(*latt_region_holder.asLCRegionPtr(), casacore::IPosition(2, 2, 3),
                        casacore::LCBox(casacore::IPosition(2, 0, 0), casacore::IPosition(2, image_shape[3], image_shape[2]),
                            casacore::IPosition(2, image_shape[3], image_shape[2])));
                    latt_region_holder = LattRegionHolder(region_ext);
                }
            }
            break;
        default:
            break;
    }
    return casacore::Slicer(start, end, stride, casacore::Slicer::endIsLast);
}

bool Frame::GetStokesTypeIndex(const string& coordinate, int& stokes_index, std::optional<int> current_stokes) {
    // Coordinate could be profile (x, y, z), stokes string (I, Q, U), or combination (Ix, Qy).
    // Returns stokes axis index for coordinate or computed stokes, and whether this index exists or can be computed.
    if (coordinate.empty() || coordinate == 'x' || coordinate == 'y' || coordinate == 'z') {
        // Profile only or blank; use current Stokes
        stokes_index = current_stokes ? *current_stokes : CurrentStokes();
        return true;
    }

    std::string stokes_string;
    if (coordinate.size() > 1 && (coordinate.back() == 'x' || coordinate.back() == 'y' || coordinate.back() == 'z')) {
        // Combination Stokes and profile string
        stokes_string = coordinate.substr(0, coordinate.size() - 1);
    } else {
        // Stokes string
        stokes_string = coordinate;
    }

    bool stokes_ok(false);

    auto stokes_type = Stokes::Get(stokes_string);
    if (stokes_type) {
        if (Stokes::IsComputed(stokes_type)) {
            stokes_index = stokes_type;

            // Recursively check if components exist for computed stokes.
            std::unordered_map<CARTA::PolarizationType, std::vector<string>> computed_stokes_components{{CARTA::Ptotal, {"Q", "U", "V"}},
                {CARTA::Plinear, {"Q", "U"}}, {CARTA::PFtotal, {"Ptotal", "I"}}, {CARTA::PFlinear, {"Plinear", "I"}},
                {CARTA::Pangle, {"Q", "U"}}};
            int test_stokes;
            for (auto& component : computed_stokes_components[stokes_type]) {
                stokes_ok = GetStokesTypeIndex(component, test_stokes);
                if (!stokes_ok) {
                    break;
                }
            }
        } else {
            if (!_loader->GetStokesIndices().empty()) {
                // Stokes are defined in image
                stokes_ok = _loader->GetStokesTypeIndex(stokes_type, stokes_index);
            } else {
                int assumed_stokes_index = (stokes_type - 1) % 4;
                if (NumStokes() > assumed_stokes_index) {
                    stokes_index = assumed_stokes_index;
                    stokes_ok = true;
                    spdlog::warn("Can not get stokes index from the header. Assuming stokes {} index is {}.", stokes_string, stokes_index);
                }
            }
        }
    }

    if (!stokes_ok) {
        spdlog::error("Spectral or spatial requirement {} failed: invalid stokes axis for image.", coordinate);
        return false;
    }

    return true;
}

std::string Frame::GetStokesType(int stokes_index) {
    auto stokes_type = CARTA::PolarizationType::POLARIZATION_TYPE_NONE;

    // Computed stokes: stokes index is equal to numeric value
    if (Stokes::IsComputed(stokes_index)) {
        stokes_type = Stokes::Get(stokes_index);
    }

    // Otherwise try to map index to type with loader
    _loader->GetStokesType(stokes_index, stokes_type);

    return Stokes::Description(stokes_type);
}

std::shared_mutex& Frame::GetActiveTaskMutex() {
    return _active_task_mutex;
}

void Frame::CloseCachedImage(const std::string& file) {
    if (_loader->GetFileName() == file) {
        _loader->CloseImageIfUpdated();
    }
}

bool Frame::GetDownsampledRasterData(
    std::vector<float>& data, int& downsampled_width, int& downsampled_height, int z, int stokes, CARTA::ImageBounds& bounds, int mip) {
    int tile_original_width = bounds.x_max() - bounds.x_min();
    int tile_original_height = bounds.y_max() - bounds.y_min();
    if (tile_original_width <= 0 || tile_original_height <= 0) {
        return false;
    }

    downsampled_width = std::ceil((float)tile_original_width / mip);
    downsampled_height = std::ceil((float)tile_original_height / mip);

    // Check does the (HDF5) loader has the right (mip) downsampled data
    if (_loader->HasMip(mip) && _loader->GetDownsampledRasterData(data, z, stokes, bounds, mip)) {
        return true;
    }

    float* data_to_downsample;
    std::vector<float> tile_data;
    bool use_loader_downsampled_data(false);

    // Check is there another downsampled data that we can use to downsample
    for (int sub_mip = 2; sub_mip < mip; ++sub_mip) {
        if (mip % sub_mip == 0) {
            int loader_mip = mip / sub_mip;
            if (_loader->HasMip(loader_mip) && _loader->GetDownsampledRasterData(tile_data, z, stokes, bounds, loader_mip)) {
                data_to_downsample = tile_data.data();
                use_loader_downsampled_data = true;
                // Reset mip
                mip = sub_mip;
                // Reset the original tile width and height
                tile_original_width = std::ceil((float)tile_original_width / loader_mip);
                tile_original_height = std::ceil((float)tile_original_height / loader_mip);
                break;
            }
        }
    }

    // Reference to cache, or vector filled by loader
    SharedAlignedDataPtr<float> slice;

    if (!use_loader_downsampled_data) {
        // Get full resolution raster tile data
        int x_min = bounds.x_min();
        int x_max = bounds.x_max() - 1;
        int y_min = bounds.y_min();
        int y_max = bounds.y_max() - 1;

        auto tile_stokes_section = GetImageSlicer(AxisRange(x_min, x_max), AxisRange(y_min, y_max), AxisRange(z), stokes);

        slice = GetSlice(tile_stokes_section);

        if (!slice) {
            return false;
        }

        data_to_downsample = slice.get();
    }

    // Get downsampled raster tile data by block averaging
    data.resize(downsampled_height * downsampled_width);
    return BlockSmooth(
        data_to_downsample, data.data(), tile_original_width, tile_original_height, downsampled_width, downsampled_height, 0, 0, mip);
}

bool Frame::SetVectorOverlayParameters(const CARTA::SetVectorOverlayParameters& message) {
    return _vector_field.SetParameters(message, _axes.stokes);
}

bool Frame::CalculateVectorField(const std::function<void(CARTA::VectorOverlayTileData&)>& callback) {
    // This can wait for a channel to load, so do it before the lock that delays closing the file
    const auto current = CurrentChannel();

    // Closing the file waits until this task has finished
    std::shared_lock lock(GetActiveTaskMutex());

    if (!IsConnected() || _vector_field.ClearParameters(callback, current.z)) {
        return true;
    }
    return DoVectorFieldCalculation(callback, current);
}

bool Frame::DoVectorFieldCalculation(const std::function<void(CARTA::VectorOverlayTileData&)>& callback, const ImageChannel& current) {
    // Get vector field settings
    int mip = _vector_field.Mip();
    bool fractional = _vector_field.Fractional();
    float threshold = _vector_field.Threshold();
    CARTA::PolarizationType threshold_option = _vector_field.ThresholdOption();
    bool calculate_pi = _vector_field.CalculatePi();
    bool calculate_pa = _vector_field.CalculatePa();
    bool current_stokes_as_pi = _vector_field.CurrStokesAsPi();
    bool current_stokes_as_pa = _vector_field.CurrStokesAsPa();

    // Get tiles
    std::vector<Tile> tiles;
    GetTiles(_dims.width, _dims.height, mip, tiles);

    // Initialize stokes maps for their flags (Stokes data needed) and indices (Stokes pixel axis)
    std::unordered_map<std::string, bool> stokes_flag{{"I", false}, {"Q", false}, {"U", false}};
    std::unordered_map<std::string, int> stokes_indices{{"I", -1}, {"Q", -1}, {"U", -1}};

    // Set stokes flags and get their indices
    bool use_threshold_I = !std::isnan(threshold) && threshold_option == CARTA::PolarizationType::I;
    stokes_flag["I"] = (fractional || use_threshold_I) && GetStokesTypeIndex("I", stokes_indices["I"]);
    stokes_flag["Q"] = (calculate_pi || calculate_pa) && GetStokesTypeIndex("Q", stokes_indices["Q"]);
    stokes_flag["U"] = (calculate_pi || calculate_pa) && GetStokesTypeIndex("U", stokes_indices["U"]);

    // Get image tiles data
    for (int i = 0; i < tiles.size(); ++i) {
        if (!IsConnected()) {
            return true;
        }
        auto& tile = tiles[i];
        auto bounds = GetImageBounds(tile, _dims.width, _dims.height, mip);
        int width, height;
        std::unordered_map<std::string, std::vector<float>> stokes_data;
        double progress = (double)(i + 1) / tiles.size();

        // Get current stokes data
        if (current_stokes_as_pi || current_stokes_as_pa) {
            if (!GetDownsampledRasterData(stokes_data["CUR"], width, height, current.z, current.stokes, bounds, mip)) {
                return false;
            }
        }

        // Get stokes data I, Q, or U
        if (calculate_pi || calculate_pa) {
            for (auto one : stokes_flag) {
                std::string stokes = one.first;
                if (stokes_flag[stokes] &&
                    !GetDownsampledRasterData(stokes_data[stokes], width, height, current.z, stokes_indices[stokes], bounds, mip)) {
                    return false;
                }
            }
        }

        // Calculate PI or PA and then send a partial response message
        _vector_field.CalculatePiPa(stokes_data, stokes_flag, tile, width, height, current.z, progress, callback);
    }
    return true;
}

} // namespace carta
