/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "Hdf5Loader.h"

#include "../Logger/Logger.h"
#include "Util/Image.h"
#include "Util/Nan.h"

namespace carta {

Hdf5Loader::Hdf5Loader(const std::string& filename) : FileLoader(filename), _hdu("0") {}

void Hdf5Loader::AllocateImage(const std::string& hdu) {
    // Explicitly handle empty HDU as the default 0
    std::string selected_hdu = hdu.empty() ? "0" : hdu;

    // Open hdf5 image with specified hdu
    if (!_image || (selected_hdu != _hdu)) {
        auto hdf5_image = new CartaHdf5Image(_filename, DataSetToString(FileInfo::Data::Image), selected_hdu);
        _image.reset(hdf5_image);
        if (!_image) {
            throw(casacore::AipsError("Error opening image"));
        }

        _hdu = selected_hdu;
        _image_shape = _image->shape();
        _num_dims = _image_shape.size();
        _has_pixel_mask = _image->hasPixelMask();
        _coord_sys = std::shared_ptr<casacore::CoordinateSystem>(static_cast<casacore::CoordinateSystem*>(_image->coordinates().clone()));
        _data_type = hdf5_image->internalDataType();

        // Load swizzled image lattice and mips. If one cannot be used, the image is read instead.
        _swizzled_image.reset();
        _mipmaps.clear();
        auto open_lattice = [&](const std::string& name, const casacore::IPosition& shape) {
            std::unique_ptr<casacore::HDF5Lattice<float>> lattice;
            try {
                lattice =
                    std::make_unique<casacore::HDF5Lattice<float>>(std::make_shared<casacore::HDF5File>(_filename), name, selected_hdu);
                if (!lattice->shape().isEqual(shape)) {
                    throw casacore::AipsError("its shape does not match the image.");
                }
            } catch (const casacore::AipsError& err) {
                spdlog::warn("Not using dataset {} of {}: {}", name, _filename, err.getMesg());
                lattice.reset();
            }
            return lattice;
        };

        if (HasData(FileInfo::Data::SWIZZLED)) {
            // The first and the last axis of XY, XYZ are swapped; W stays last
            auto swizzled_shape = _image_shape;
            std::swap(swizzled_shape[0], swizzled_shape[std::min<size_t>(_num_dims, 3) - 1]);
            _swizzled_image = open_lattice(DataSetToString(FileInfo::Data::SWIZZLED), swizzled_shape);
        }

        // save the data layout and known mips
        auto dset = hdf5_image->Lattice().array();
        _layout = H5Pget_layout(H5Dget_create_plist(dset->getHid()));

        if (HasData("MipMaps/DATA")) {
            std::vector<casacore::String> mip_names;
            try {
                mip_names = casacore::HDF5Group::linkNames(casacore::HDF5Group(hdf5_image->Group()->getHid(), "MipMaps/DATA", true));
            } catch (const casacore::AipsError& err) {
                spdlog::warn("Not using the mipmaps of {}: {}", _filename, err.getMesg());
            }
            std::regex re("DATA_XY_([1-9]\\d{0,8})");
            for (auto& name : mip_names) {
                std::smatch match;
                if (std::regex_match(name, match, re) && match.size() > 1) {
                    int mip = std::stoi(match.str(1));
                    auto mip_shape = _image_shape;
                    for (size_t axis = 0; axis < std::min<size_t>(_num_dims, 2); ++axis) {
                        mip_shape[axis] = (mip_shape[axis] + mip - 1) / mip;
                    }
                    auto mipmap = open_lattice(fmt::format("MipMaps/DATA/{}", name), mip_shape);
                    if (!mipmap) {
                        // Without mipmaps the full image is cached, which is needed for the tiles of this one
                        _mipmaps.clear();
                        break;
                    }
                    _mipmaps[mip] = std::move(mipmap);
                }
            }
        }
    }
}

bool Hdf5Loader::HasData(std::string ds_name) const {
    if (!_image) {
        return false;
    }

    CartaHdf5Image* hdf5_image = dynamic_cast<CartaHdf5Image*>(_image.get());
    auto group_ptr = hdf5_image->Group();
    return casacore::HDF5Group::exists(*group_ptr, ds_name);
}

// We assume that the main image dataset is always loaded and therefore available.
// For everything else, we refer back to the file.
bool Hdf5Loader::HasData(FileInfo::Data ds) const {
    switch (ds) {
        case FileInfo::Data::Image:
            return true;
        case FileInfo::Data::XY:
            return _num_dims >= 2;
        case FileInfo::Data::XYZ:
            return _num_dims >= 3;
        case FileInfo::Data::XYZW:
            return _num_dims >= 4;
        case FileInfo::Data::MASK:
            return _has_pixel_mask;
        default:
            std::string ds_name(DataSetToString(ds));
            if (ds_name.empty()) {
                return false;
            }
            return HasData(ds_name);
    }
}

casacore::Lattice<float>* Hdf5Loader::LoadSwizzledData() {
    // swizzled data returns a Lattice
    return _swizzled_image.get();
}

casacore::Lattice<float>* Hdf5Loader::LoadMipMapData(int mip) {
    // mipmap data returns a Lattice
    return _mipmaps[mip].get();
}

std::string Hdf5Loader::DataSetToString(FileInfo::Data ds) const {
    static std::unordered_map<FileInfo::Data, std::string, EnumClassHash> um = {
        {FileInfo::Data::Image, "DATA"},
        {FileInfo::Data::YX, "SwizzledData/YX"},
        {FileInfo::Data::ZYX, "SwizzledData/ZYX"},
        {FileInfo::Data::ZYXW, "SwizzledData/ZYXW"},
        {FileInfo::Data::STATS, "Statistics"},
        {FileInfo::Data::STATS_2D, "Statistics/XY"},
        {FileInfo::Data::STATS_2D_MIN, "Statistics/XY/MIN"},
        {FileInfo::Data::STATS_2D_MAX, "Statistics/XY/MAX"},
        {FileInfo::Data::STATS_2D_SUM, "Statistics/XY/SUM"},
        {FileInfo::Data::STATS_2D_SUMSQ, "Statistics/XY/SUM_SQ"},
        {FileInfo::Data::STATS_2D_NANS, "Statistics/XY/NAN_COUNT"},
        {FileInfo::Data::STATS_2D_HIST, "Statistics/XY/HISTOGRAM"},
        {FileInfo::Data::STATS_2D_PERCENT, "Statistics/XY/PERCENTILES"},
        {FileInfo::Data::STATS_3D, "Statistics/XYZ"},
        {FileInfo::Data::STATS_3D_MIN, "Statistics/XYZ/MIN"},
        {FileInfo::Data::STATS_3D_MAX, "Statistics/XYZ/MAX"},
        {FileInfo::Data::STATS_3D_SUM, "Statistics/XYZ/SUM"},
        {FileInfo::Data::STATS_3D_SUMSQ, "Statistics/XYZ/SUM_SQ"},
        {FileInfo::Data::STATS_3D_NANS, "Statistics/XYZ/NAN_COUNT"},
        {FileInfo::Data::STATS_3D_HIST, "Statistics/XYZ/HISTOGRAM"},
        {FileInfo::Data::STATS_3D_PERCENT, "Statistics/XYZ/PERCENTILES"},
        {FileInfo::Data::RANKS, "PERCENTILE_RANKS"},
    };

    switch (ds) {
        case FileInfo::Data::XY:
            return _num_dims == 2 ? DataSetToString(FileInfo::Data::Image) : "";
        case FileInfo::Data::XYZ:
            return _num_dims == 3 ? DataSetToString(FileInfo::Data::Image) : "";
        case FileInfo::Data::XYZW:
            return _num_dims == 4 ? DataSetToString(FileInfo::Data::Image) : "";
        case FileInfo::Data::SWIZZLED:
            switch (_num_dims) {
                case 2:
                    return DataSetToString(FileInfo::Data::YX);
                case 3:
                    return DataSetToString(FileInfo::Data::ZYX);
                case 4:
                    return DataSetToString(FileInfo::Data::ZYXW);
                default:
                    return "";
            }
        default:
            return (um.find(ds) != um.end()) ? um[ds] : "";
    }
}

bool Hdf5Loader::HasMip(int mip) const {
    return _mipmaps.find(mip) != _mipmaps.end();
}

// TODO: The datatype used to create the HDF5DataSet has to match the native type exactly, but the data can be read into an array of the
// same type class. We cannot guarantee a particular native type -- e.g. some files use doubles instead of floats. This necessitates this
// complicated templating, at least for now.
const casacore::IPosition Hdf5Loader::GetStatsDataShape(FileInfo::Data ds) {
    auto image = GetImage();
    if (!image) {
        return casacore::IPosition();
    }

    CartaHdf5Image* hdf5_image = dynamic_cast<CartaHdf5Image*>(image.get());
    auto data_type = casacore::HDF5DataSet::getDataType(hdf5_image->Group()->getHid(), DataSetToString(ds));

    switch (data_type) {
        case casacore::TpInt: {
            return GetStatsDataShapeTyped<casacore::Int>(ds);
        }
        case casacore::TpInt64: {
            return GetStatsDataShapeTyped<casacore::Int64>(ds);
        }
        case casacore::TpFloat: {
            return GetStatsDataShapeTyped<casacore::Float>(ds);
        }
        case casacore::TpDouble: {
            return GetStatsDataShapeTyped<casacore::Double>(ds);
        }
        default:
            throw casacore::HDF5Error("Dataset " + DataSetToString(ds) + " has an unsupported datatype.");
    }
}

// TODO: The datatype used to create the HDF5DataSet has to match the native type exactly, but the data can be read into an array of the
// same type class. We cannot guarantee a particular native type -- e.g. some files use doubles instead of floats. This necessitates this
// complicated templating, at least for now.
std::unique_ptr<casacore::ArrayBase> Hdf5Loader::GetStatsData(FileInfo::Data ds) {
    auto image = GetImage();
    if (!image) {
        throw casacore::HDF5Error("Cannot get dataset " + DataSetToString(ds) + " from invalid image.");
    }

    CartaHdf5Image* hdf5_image = dynamic_cast<CartaHdf5Image*>(image.get());
    auto data_type = casacore::HDF5DataSet::getDataType(hdf5_image->Group()->getHid(), DataSetToString(ds));

    switch (data_type) {
        case casacore::TpInt: {
            return GetStatsDataTyped<casacore::Int, casacore::Int64>(ds);
        }
        case casacore::TpInt64: {
            return GetStatsDataTyped<casacore::Int64, casacore::Int64>(ds);
        }
        case casacore::TpFloat: {
            return GetStatsDataTyped<casacore::Float, casacore::Float>(ds);
        }
        case casacore::TpDouble: {
            return GetStatsDataTyped<casacore::Double, casacore::Float>(ds);
        }
        default:
            throw casacore::HDF5Error("Dataset " + DataSetToString(ds) + " has an unsupported datatype.");
    }
}

bool Hdf5Loader::GetCursorSpectralData(
    std::vector<float>& data, int stokes, int cursor_x, int count_x, int cursor_y, int count_y, std::mutex& image_mutex) {
    bool data_ok(false);
    if (_swizzled_image) {
        casacore::Slicer slicer;
        if (_num_dims == 4) {
            slicer = casacore::Slicer(
                casacore::IPosition(4, 0, cursor_y, cursor_x, stokes), casacore::IPosition(4, _dims.depth, count_y, count_x, 1));
        } else if (_num_dims == 3) {
            slicer = casacore::Slicer(casacore::IPosition(3, 0, cursor_y, cursor_x), casacore::IPosition(3, _dims.depth, count_y, count_x));
        }

        data.resize(_dims.depth * count_y * count_x);
        casacore::Array<float> tmp(slicer.length(), data.data(), casacore::StorageInitPolicy::SHARE);
        std::lock_guard<std::mutex> lguard(image_mutex);
        try {
            LoadSwizzledData()->doGetSlice(tmp, slicer);
            data_ok = true;
        } catch (casacore::AipsError& err) {
            spdlog::warn("Could not load cursor spectral data from swizzled HDF5 dataset. AIPS ERROR: {}", err.getMesg());
        }
    }
    return data_ok;
}

bool Hdf5Loader::UseRegionSpectralData(const casacore::IPosition& region_shape, std::mutex& image_mutex) {
    if (!_swizzled_image) {
        return false;
    }

    int width = region_shape(0);
    int height = region_shape(1);
    int depth = _dims.depth;

    // Using the normal dataset may be faster if the region is wider than it is deep.
    // This is an initial estimate; we need to examine casacore's algorithm in more detail.
    if (height * depth < width) {
        return false;
    }

    return true;
}

bool Hdf5Loader::GetRegionSpectralData(int region_id, const AxisRange& spectral_range, int stokes,
    const casacore::ArrayLattice<casacore::Bool>& mask, const casacore::IPosition& origin, std::mutex& image_mutex,
    std::map<CARTA::StatsType, std::vector<double>>& results, float& progress) {
    // Return calculated stats if valid and complete,
    // or return accumulated stats for the next incomplete "x" slice of swizzled data (chan vs y).
    // Calling function should check for complete progress when x-range of region is complete
    // Mask is 2D mask for region only

    if (!_swizzled_image) {
        return false;
    }

    bool all_z = spectral_range.from == 0 && (spectral_range.to == ALL_Z || spectral_range.to == _dims.depth - 1);
    AxisRange z_range(spectral_range.from, spectral_range.to);
    if (all_z) {
        z_range.to = _dims.depth - 1;
    }

    // Find the region stats, or start new ones if there are none or they are for another mask or channel range
    auto region_stats_id = FileInfo::RegionStatsId(region_id, stokes);
    casacore::IPosition mask_shape(mask.shape());
    const auto& mask_array = mask.asArray();
    std::shared_ptr<FileInfo::RegionSpectralStats> region_stats;
    std::unique_lock<std::mutex> map_lock(_region_stats_mutex);
    auto stats_it = _region_stats.find(region_stats_id);
    if (stats_it != _region_stats.end()) {
        region_stats = stats_it->second;
    }
    map_lock.unlock();
    if (!region_stats || !region_stats->IsValid(origin, mask_array, z_range)) {
        auto new_stats = std::make_shared<FileInfo::RegionSpectralStats>(origin, mask_array, z_range);
        map_lock.lock();
        auto& entry = _region_stats[region_stats_id];
        // Use the stats of another request for the same region, if it started them first
        if (!entry || entry == region_stats || !entry->IsValid(origin, mask_array, z_range)) {
            entry = new_stats;
        }
        region_stats = entry;
        map_lock.unlock();
    }

    // Several requests may accumulate or read the stats of the same region. Each call adds one slice only.
    std::lock_guard<std::mutex> region_stats_lock(region_stats->mutex);

    // Check if region stats calculated; always false for temporary regions for spatial profile and pv image
    if (region_stats->IsCompleted()) {
        results = region_stats->stats;
        progress = 1.0;
        return true;
    }

    int width = mask_shape(0);
    int height = mask_shape(1);
    int depth = z_range.to - z_range.from + 1;
    double flux_factor = FluxDensityFactor();

    int x_min = origin(0);
    int y_min = origin(1);

    auto& stats = region_stats->stats;
    auto& num_pixels = stats[CARTA::StatsType::NumPixels];
    auto& nan_count = stats[CARTA::StatsType::NanCount];
    auto& sum = stats[CARTA::StatsType::Sum];
    auto& mean = stats[CARTA::StatsType::Mean];
    auto& rms = stats[CARTA::StatsType::RMS];
    auto& sigma = stats[CARTA::StatsType::Sigma];
    auto& sum_sq = stats[CARTA::StatsType::SumSq];
    auto& min = stats[CARTA::StatsType::Min];
    auto& max = stats[CARTA::StatsType::Max];
    auto& extrema = stats[CARTA::StatsType::Extrema];
    auto& flux = stats[CARTA::StatsType::FluxDensity];

    // get the start of X
    size_t x_start = region_stats->latest_x;

    // Set initial values of stats, or those set to NAN in previous iterations
    for (size_t z = 0; z < depth; z++) {
        if ((x_start == 0) || (num_pixels[z] == 0)) {
            min[z] = std::numeric_limits<float>::max();
            max[z] = std::numeric_limits<float>::lowest();
            num_pixels[z] = 0;
            nan_count[z] = 0;
            sum[z] = 0;
            sum_sq[z] = 0;
        }
    }

    // Lambda to calculate additional stats
    auto calculate_stats = [&]() {
        double sum_z, sum_sq_z;
        uint64_t num_pixels_z;

        for (size_t z = 0; z < depth; z++) {
            if (num_pixels[z]) {
                sum_z = sum[z];
                sum_sq_z = sum_sq[z];
                num_pixels_z = num_pixels[z];

                mean[z] = sum_z / num_pixels_z;
                rms[z] = sqrt(sum_sq_z / num_pixels_z);
                sigma[z] = num_pixels_z > 1 ? sqrt((sum_sq_z - (sum_z * sum_z / num_pixels_z)) / (num_pixels_z - 1)) : 0;
                extrema[z] = (abs(min[z]) > abs(max[z]) ? min[z] : max[z]);

                flux[z] = sum_z * flux_factor;
            } else {
                // if there are no valid values, set all stats to NaN except the value and NaN counts
                for (auto& kv : stats) {
                    switch (kv.first) {
                        case CARTA::StatsType::NanCount:
                        case CARTA::StatsType::NumPixels:
                            break;
                        default:
                            kv.second[z] = DOUBLE_NAN;
                            break;
                    }
                }
            }
        }
    };

    size_t delta_x = INIT_DELTA_Z; // since data is swizzled, third axis is x not z
    size_t max_x = x_start + delta_x;
    if (max_x > width) {
        max_x = width;
    }
    std::vector<float> slice_data;

    for (size_t x = x_start; x < max_x; ++x) {
        if (!GetCursorSpectralData(slice_data, stokes, x + x_min, 1, y_min, height, image_mutex)) {
            // The stats have only some columns of this step, so the next call must start again
            region_stats->latest_x = 0;
            return false;
        }

        for (size_t y = 0; y < height; y++) {
            // skip all Z values for masked pixels
            if (!mask.getAt(casacore::IPosition(2, x, y))) {
                continue;
            }

            for (size_t z = z_range.from; z < z_range.to + 1; z++) {
                double v = slice_data[y * _dims.depth + z];

                // skip all NaN pixels
                if (std::isfinite(v)) {
                    size_t z_index = z - z_range.from;
                    num_pixels[z_index] += 1;
                    sum[z_index] += v;
                    sum_sq[z_index] += v * v;
                    min[z_index] = std::min(min[z_index], v);
                    max[z_index] = std::max(max[z_index], v);
                }
            }
        }
    }

    // Calculate partial stats
    calculate_stats();

    results = region_stats->stats;
    if (max_x == width) {
        progress = 1.0;
    } else {
        progress = (float)max_x / width;
    }

    // Update starting x for next time
    region_stats->latest_x = max_x;

    if (progress >= 1.0) {
        if (region_id <= TEMP_REGION_ID) {
            // clear for next temp region, unless another request has replaced the stats
            map_lock.lock();
            auto it = _region_stats.find(region_stats_id);
            if (it != _region_stats.end() && it->second == region_stats) {
                _region_stats.erase(it);
            }
            map_lock.unlock();
        } else {
            // the stats calculation is completed
            region_stats->completed = true;
        }
    }

    return true;
}

void Hdf5Loader::RemoveRegionSpectralData(int region_id) {
    std::lock_guard<std::mutex> region_stats_lock(_region_stats_mutex);
    for (auto it = _region_stats.begin(); it != _region_stats.end();) {
        if (region_id == ALL_REGIONS || it->first.region_id == region_id) {
            it = _region_stats.erase(it);
        } else {
            ++it;
        }
    }
}

bool Hdf5Loader::GetDownsampledRasterData(
    std::vector<float>& data, int z, int stokes, CARTA::ImageBounds& bounds, int mip, std::mutex& image_mutex) {
    if (!HasMip(mip)) {
        return false;
    }

    bool data_ok(false);

    const int xmin = std::ceil((float)bounds.x_min() / mip);
    const int ymin = std::ceil((float)bounds.y_min() / mip);
    const int xmax = std::ceil((float)bounds.x_max() / mip);
    const int ymax = std::ceil((float)bounds.y_max() / mip);

    const int w = xmax - xmin;
    const int h = ymax - ymin;

    casacore::Slicer slicer;
    if (_num_dims == 4) {
        slicer = casacore::Slicer(casacore::IPosition(4, xmin, ymin, z, stokes), casacore::IPosition(4, w, h, 1, 1));
    } else if (_num_dims == 3) {
        slicer = casacore::Slicer(casacore::IPosition(3, xmin, ymin, z), casacore::IPosition(3, w, h, 1));
    } else if (_num_dims == 2) {
        slicer = casacore::Slicer(casacore::IPosition(2, xmin, ymin), casacore::IPosition(2, w, h));
    } else {
        return false;
    }

    data.resize(w * h);
    casacore::Array<float> tmp(slicer.length(), data.data(), casacore::StorageInitPolicy::SHARE);

    std::lock_guard<std::mutex> lguard(image_mutex);
    try {
        LoadMipMapData(mip)->doGetSlice(tmp, slicer);
        data_ok = true;
    } catch (casacore::AipsError& err) {
        std::cerr << "Could not load MipMap data. AIPS ERROR: " << err.getMesg() << std::endl;
    }

    return data_ok;
}

bool Hdf5Loader::GetChunk(
    std::vector<float>& data, int& data_width, int& data_height, int min_x, int min_y, int z, int stokes, std::mutex& image_mutex) {
    bool data_ok(false);

    data_width = std::min(CHUNK_SIZE, (int)_dims.width - min_x);
    data_height = std::min(CHUNK_SIZE, (int)_dims.height - min_y);

    StokesSource stokes_source(stokes, AxisRange(z), AxisRange(min_x, min_x + data_width - 1), AxisRange(min_y, min_y + data_height - 1));
    if (!stokes_source.IsOriginalImage()) { // Reset the start position of the slicer as 0 for the computed stokes image
        stokes = 0;
        z = 0;
        min_x = 0;
        min_y = 0;
    }

    casacore::Slicer slicer;
    if (_num_dims == 4) {
        slicer = casacore::Slicer(casacore::IPosition(4, min_x, min_y, z, stokes), casacore::IPosition(4, data_width, data_height, 1, 1));
    } else if (_num_dims == 3) {
        slicer = casacore::Slicer(casacore::IPosition(3, min_x, min_y, z), casacore::IPosition(3, data_width, data_height, 1));
    } else if (_num_dims == 2) {
        slicer = casacore::Slicer(casacore::IPosition(2, min_x, min_y), casacore::IPosition(2, data_width, data_height));
    }

    data.resize(data_width * data_height);
    casacore::Array<float> tmp(slicer.length(), data.data(), casacore::StorageInitPolicy::SHARE);

    std::lock_guard<std::mutex> lguard(image_mutex);
    try {
        GetSlice(tmp, StokesSlicer(stokes_source, slicer));
        data_ok = true;
    } catch (casacore::AipsError& err) {
        std::cerr << "Could not load image tile. AIPS ERROR: " << err.getMesg() << std::endl;
    }

    return data_ok;
}

bool Hdf5Loader::UseTileCache() const {
    return _layout == H5D_CHUNKED;
}

} // namespace carta
