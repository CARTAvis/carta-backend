/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "FitsLoader.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>

#include <chrono>

#include <casacore/casa/OS/HostInfo.h>
#include <casacore/images/Images/FITSImage.h>

#include "CartaFitsImage.h"
#include "ImageStats/StatsCalculator.h"
#include "CompressedFits.h"
#include "FitsUtil.h"
#include "Util/Casacore.h"
#include "Util/FileSystem.h"

namespace carta {

FitsLoader::FitsLoader(const std::string& filename, bool is_gz, bool is_http)
    : FileLoader(filename, "", is_gz, is_http), _is_http(is_http), _pixel_fd(-1), _pixel_offset(0) {}

FitsLoader::~FitsLoader() {
    ClosePixelFile();

    // Remove decompressed fits.gz file
    auto unzip_path = fs::path(_unzip_file);
    std::error_code error_code;
    if (fs::exists(unzip_path, error_code)) {
        fs::remove(unzip_path);
    }
}

void FitsLoader::AllocateImage(const std::string& hdu) {
    // Open image file as a casacore::ImageInterface<float>

    // Convert string to FITS hdu number
    casacore::uInt hdu_num(_is_http ? 0 : FileInfo::GetFitsHdu(hdu));

    if (!_image || (hdu_num != _hdu_num)) {
        bool gz_mem_ok(true);

        if (_is_gz) {
            // Determine whether to load into memory or decompress on disk.
            // Do not check memory if for headers only.
            // Error if failure reading naxis/bitpix headers.
            CompressedFits fits_gz(_filename);
            auto required_mem_kB = fits_gz.GetDecompressSize();

            if (required_mem_kB == 0) {
                throw(casacore::AipsError("Error reading FITS gz file."));
            }

            auto free_mem_kB = casacore::HostInfo::memoryFree();
            gz_mem_ok = (free_mem_kB > required_mem_kB);
            spdlog::debug("required mem={} kB, free mem={} kB, access file in memory={}", required_mem_kB, free_mem_kB, gz_mem_ok);

            if (!gz_mem_ok) {
                std::string error;
                if (!fits_gz.DecompressGzFile(_unzip_file, error)) {
                    throw(casacore::AipsError("Decompress FITS gz file failed: " + error));
                }
            }
        }

        // Default is casacore::FITSImage; if fails, try CartaFitsImage
        bool use_casacore_fits(true);

        if (_is_http) {
            use_casacore_fits = false;
        } else {
            std::string error;
            auto num_headers = GetNumImageHeaders(hdu_num, error);

            if (num_headers == 0) {
                throw(casacore::AipsError(error));
            }

            if (num_headers > 2000) {
                // casacore::FITSImage parses HISTORY
                use_casacore_fits = false;
            }
        }

        try {
            if (_is_gz) {
                if (gz_mem_ok) {
                    // Use cfitsio to access data in CartaFitsImage.
                    // casacore throws exception "No data in the zeroth or first extension"
                    use_casacore_fits = false;
                    _image.reset(new CartaFitsImage(_filename, hdu_num));
                } else {
                    // use casacore for unzipped FITS file
                    _image.reset(new casacore::FITSImage(_unzip_file, 0, hdu_num));
                }
            } else if (_is_http) {
                _image.reset(new CartaFitsImage(_filename, hdu_num, true));
            } else if (use_casacore_fits) {
                if (Is64BitBeamsTable()) {
                    use_casacore_fits = false;
                    _image.reset(new CartaFitsImage(_filename, hdu_num));
                } else {
                    _image.reset(new casacore::FITSImage(_filename, 0, hdu_num));
                }
            } else {
                _image.reset(new CartaFitsImage(_filename, hdu_num));
            }
        } catch (const casacore::AipsError& err) {
            if (use_casacore_fits) {
                // casacore::FITSImage failed, try CartaFitsImage
                try {
                    use_casacore_fits = false;
                    _image.reset(new CartaFitsImage(_filename, hdu_num));
                } catch (const casacore::AipsError& err) {
                    spdlog::error(err.getMesg());
                }
            } else {
                auto error = err.getMesg();
                spdlog::error(error);
                throw(casacore::AipsError(error));
            }
        }

        if (!_image) {
            throw(casacore::AipsError("Error loading FITS image."));
        }

        // Remove restoring beam if not in headers unless AIPS beam support enabled
        ResetImageBeam(hdu_num);

        _hdu = hdu;
        _hdu_num = hdu_num;

        _image_shape = _image->shape();
        _num_dims = _image_shape.size();
        _has_pixel_mask = _image->hasPixelMask();
        _coord_sys = std::shared_ptr<casacore::CoordinateSystem>(static_cast<casacore::CoordinateSystem*>(_image->coordinates().clone()));

        if (use_casacore_fits) {
            casacore::FITSImage* fits_image = dynamic_cast<casacore::FITSImage*>(_image.get());
            _data_type = fits_image->internalDataType();
        } else {
            CartaFitsImage* fits_image = dynamic_cast<CartaFitsImage*>(_image.get());
            _data_type = fits_image->internalDataType();
        }

        OpenPixelFile(hdu_num);
    }
}

void FitsLoader::ClosePixelFile() {
    std::unique_lock lock(_pixel_mutex);
    if (_pixel_fd >= 0) {
        close(_pixel_fd);
        _pixel_fd = -1;
    }
}

void FitsLoader::OpenPixelFile(unsigned int hdu_num) {
    // Find where the pixels start, if they can be read without cfitsio or casacore:
    // an uncompressed local file with 32-bit float pixels and no scaling.
    ClosePixelFile();

    if (_is_gz || _is_http) {
        return;
    }

    fitsfile* fptr(nullptr);
    int hdu_type(0);
    if (!OpenHdu(hdu_num, fptr, hdu_type)) {
        return;
    }

    int status(0), bitpix(0), naxis(0);
    std::vector<LONGLONG> naxes(_image_shape.size(), 0);
    LONGLONG data_start(0);
    bool usable = (hdu_type == IMAGE_HDU) && !fits_is_compressed_image(fptr, &status);

    if (usable) {
        fits_get_img_type(fptr, &bitpix, &status);
        fits_get_img_dim(fptr, &naxis, &status);
        usable = (status == 0) && (bitpix == FLOAT_IMG) && (naxis == _image_shape.size());
    }

    if (usable) {
        fits_get_img_sizell(fptr, naxis, naxes.data(), &status);
        for (int i = 0; i < naxis; ++i) {
            usable &= (naxes[i] == _image_shape(i));
        }

        // Missing scale keywords mean no scaling
        double bscale(1.0), bzero(0.0);
        int key_status(0);
        fits_read_key(fptr, TDOUBLE, "BSCALE", &bscale, nullptr, &key_status);
        key_status = 0;
        fits_read_key(fptr, TDOUBLE, "BZERO", &bzero, nullptr, &key_status);
        usable &= (bscale == 1.0) && (bzero == 0.0);

        fits_get_hduaddrll(fptr, nullptr, &data_start, nullptr, &status);
        usable &= (status == 0);
    }

    status = 0;
    fits_close_file(fptr, &status);

    if (usable) {
        std::unique_lock lock(_pixel_mutex);
        _pixel_fd = open(_filename.c_str(), O_RDONLY);
        _pixel_offset = data_start;
    }
}

bool FitsLoader::ReadPixelSpectrum(float* data, off_t first_pixel, off_t z_step, int num_z) {
    // Each channel is one small read far from the next, so reads in parallel are faster when the file is not in memory.
    // pread does not move the file position, so threads can share the descriptor.
    bool ok(true);
#pragma omp parallel for reduction(&& : ok) if (num_z >= 64)
    for (int i = 0; i < num_z; ++i) {
        uint32_t value;
        off_t offset = _pixel_offset + (first_pixel + z_step * i) * sizeof(value);
        if (pread(_pixel_fd, &value, sizeof(value), offset) == sizeof(value)) {
            value = ntohl(value); // FITS is big-endian
            memcpy(data + i, &value, sizeof(value));
        } else {
            ok = false;
        }
    }
    return ok;
}

bool FitsLoader::PixelPosition(int x, int y, int stokes, off_t& first_pixel, off_t& z_step) {
    if ((_axes.z < 0) || ((_axes.stokes < 0) && (stokes != 0))) {
        return false;
    }

    off_t axis_step(1);
    first_pixel = 0;
    for (int axis = 0; axis < _image_shape.size(); ++axis) {
        int index(0);
        if (axis == 0) {
            index = x;
        } else if (axis == 1) {
            index = y;
        } else if (axis == _axes.z) {
            z_step = axis_step;
        } else if (axis == _axes.stokes) {
            index = stokes;
        }

        if ((index < 0) || (index >= _image_shape(axis))) {
            return false;
        }

        first_pixel += axis_step * index;
        axis_step *= _image_shape(axis);
    }
    return true;
}

bool FitsLoader::GetCursorSpectralData(std::vector<float>& data, int stokes, int cursor_x, int count_x, int cursor_y, int count_y,
    std::mutex& /*image_mutex*/, const SpectralReadProgress& progress) {
    std::shared_lock lock(_pixel_mutex);
    // One pixel only. For several pixels, the HDF5 loader puts the channel axis fastest.
    off_t first_pixel(0), z_step(0);
    if ((_pixel_fd < 0) || (count_x != 1) || (count_y != 1) || !PixelPosition(cursor_x, cursor_y, stokes, first_pixel, z_step)) {
        return false;
    }

    // NaN, not zero, for the channels not read yet. The caller sends the buffer before it is full.
    const int depth = _image_shape(_axes.z);
    data.assign(depth, FLOAT_NAN);

    // Read in steps of about TARGET_DELTA_TIME, so that the caller can send partial profiles and stop the read
    int step = progress ? std::min(depth, 1024) : depth;
    for (int z = 0; z < depth;) {
        int num_z = std::min(step, depth - z);
        auto t_start = std::chrono::steady_clock::now();
        if (!ReadPixelSpectrum(data.data() + z, first_pixel + z_step * z, z_step, num_z)) {
            spdlog::warn("Could not read the cursor spectrum of a FITS image from its file.");
            data.clear();
            return false;
        }

        z += num_z;
        if (progress && !progress(z, depth)) {
            data.clear();
            return false;
        }

        auto dt = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_start).count();
        step = std::clamp(num_z * TARGET_DELTA_TIME / std::max(dt, 1e-3), 64.0, (double)depth);
    }

    return true;
}

int FitsLoader::GetNumImageHeaders(unsigned int hdu_num, std::string& error) {
    // Return number of FITS headers if image hdu, 0 if error.
    int num_headers(0);

    // Open file read-only
    fitsfile* fptr(nullptr);
    int hdu_type;
    if (!OpenHdu(hdu_num, fptr, hdu_type)) {
        return num_headers;
    }

    if (hdu_type != IMAGE_HDU) {
        error = "HDU is not an image.";
        return num_headers;
    }

    // Check if image exists in HDU
    std::string key("NAXIS");
    char* comment(nullptr); // unused
    int status(0), naxis(0);
    fits_read_key(fptr, TINT, key.c_str(), &naxis, comment, &status);
    if (naxis == 0) {
        error = "HDU image is empty.";
        return num_headers;
    }

    fits_get_hdrspace(fptr, &num_headers, nullptr, &status);
    fits_close_file(fptr, &status);

    return num_headers;
}

void FitsLoader::ResetImageBeam(unsigned int hdu_num) {
    // Remove restoring beam not if not in header entries.
    // If supporting AIPS beam, use last beam from history instead.
    // Remote files can't have restoring beams
    if (!_image || _is_http) {
        return;
    }

    // Check for single beam not set from beam table or headers
    auto image_info = _image->imageInfo();
    bool has_single_beam = image_info.hasBeam() && image_info.getBeamSet().hasSingleBeam();

    if (has_single_beam && !HasBeamsTable() && !HasBeamHeaders(hdu_num)) {
        // Remove beam set by casacore from first history beam
        image_info.removeRestoringBeam();
        _image->setImageInfo(image_info);

        if (_support_aips_beam) {
            // Set beam from last history header instead
            casacore::Quantity major, minor, pa;
            if (GetLastHistoryBeam(hdu_num, major, minor, pa)) {
                image_info.setRestoringBeam(major, minor, pa);
                _image->setImageInfo(image_info);
                _is_history_beam = true;
            }
        }
    }
}

bool FitsLoader::HasBeamsTable() {
    fitsfile* fptr(nullptr);
    if (!OpenBeamsTable(fptr)) {
        return false;
    }

    int status(0);
    fits_close_file(fptr, &status);
    return true;
}

bool FitsLoader::HasBeamHeaders(unsigned int hdu_num) {
    // Check headers for BMAJ, BMIN, BPA keywords
    fitsfile* fptr(nullptr);
    int hdu_type;
    if (!OpenHdu(hdu_num, fptr, hdu_type)) {
        return false;
    }

    // Read headers
    std::string record(80, 0);
    int status(0), key_num(1);
    bool bmaj_found(false), bmin_found(false), bpa_found(false);
    bool found_beam(false);

    while (status == 0 && !found_beam) {
        fits_read_record(fptr, key_num++, record.data(), &status);

        if (status == 0) {
            std::string keyword = record.substr(0, 4);
            bmaj_found |= (keyword == "BMAJ");
            bmin_found |= (keyword == "BMIN");
            bpa_found |= (keyword == "BPA ");
        }

        found_beam = bmaj_found && bmin_found && bpa_found;
    }

    // Close file
    status = 0;
    fits_close_file(fptr, &status);

    return found_beam;
}

bool FitsLoader::GetLastHistoryBeam(unsigned int hdu_num, casacore::Quantity& major, casacore::Quantity& minor, casacore::Quantity& pa) {
    // Check HISTORY headers for BMAJ, BMIN, BPA, Beam keywords
    // Check headers for BMAJ, BMIN, BPA keywords
    fitsfile* fptr(nullptr);
    int hdu_type;
    if (!OpenHdu(hdu_num, fptr, hdu_type)) {
        return false;
    }

    // Read headers in order, keep the last one
    int status(0), key_num(1);
    bool found_history_beam(false);

    while (status == 0) {
        std::string record(80, 0);
        fits_read_record(fptr, key_num++, record.data(), &status);

        if ((status == 0) && (record.substr(0, 7) == "HISTORY") &&
            ((record.find("Beam") != std::string::npos) || (record.find("BMAJ") != std::string::npos))) {
            std::string bmaj, bmin, bpa;
            if (ParseHistoryBeamHeader(record, bmaj, bmin, bpa)) {
                try {
                    // Set return values if readQuantity succeeds
                    casacore::Quantity qmajor, qminor, qpa;
                    casacore::readQuantity(qmajor, bmaj);
                    casacore::readQuantity(qminor, bmin);
                    casacore::readQuantity(qpa, bpa);

                    major = qmajor;
                    minor = qminor;
                    pa = qpa;
                    found_history_beam = true;
                } catch (const casacore::AipsError& err) {
                    spdlog::debug("Unable to set history header beam {}, unexpected format.", record);
                }
            }
        }
    }

    return found_history_beam;
}

bool FitsLoader::Is64BitBeamsTable() {
    // Returns whether FITS file has BEAMS table with TDOUBLE type
    fitsfile* fptr(nullptr);
    if (!OpenBeamsTable(fptr)) {
        spdlog::debug("Could not find BEAMS table.");
        return false;
    }

    // Get BEAMS columns data type
    int casesen(CASEINSEN), colnum(0), typecode(0), status(0);
    long repeat, width;
    std::vector<std::string> keys = {"BMAJ", "BMIN", "BPA"};
    for (auto& key : keys) {
        status = 0;
        fits_get_colnum(fptr, casesen, key.data(), &colnum, &status);
        fits_get_coltype(fptr, colnum, &typecode, &repeat, &width, &status);
        if (typecode == TDOUBLE) {
            fits_close_file(fptr, &status);
            spdlog::warn("Using CARTA FITS image for BEAMS table with 64-bit parameters.");
            return true;
        }
    }

    fits_close_file(fptr, &status);
    return false;
}

bool FitsLoader::OpenHdu(unsigned int hdu_num, fitsfile*& fptr, int& hdu_type) {
    // Open FITS file hdu.  Returns success.
    // If success, returns fptr moved to hdu, and hdu type, else closes fptr.
    int status(0);

    // Open file and move to hdu
    fits_open_diskfile(&fptr, _filename.c_str(), 0, &status);
    if (status) {
        spdlog::error("Failed to open FITS file: {}", _filename);
        return false;
    }

    int hdu(hdu_num + 1); // 1-based for FITS
    fits_movabs_hdu(fptr, hdu, &hdu_type, &status);
    if (status) {
        spdlog::error("Failed to advance to FITS hdu {}", hdu_num + 1);
        status = 0;
        fits_close_file(fptr, &status);
        return false;
    }
    return true;
}

bool FitsLoader::OpenBeamsTable(fitsfile*& fptr) {
    // Open binary table with name BEAMS.  Returns success.
    // If success, returns fptr moved to beams table hdu, else closes fptr.
    int status(0);
    fits_open_diskfile(&fptr, _filename.c_str(), 0, &status);

    if (status) {
        spdlog::error("Failed to open FITS file: {}", _filename);
        return false;
    }

    // Open binary table extension with name BEAMS
    bool has_beams_table(false);
    int hdutype(BINARY_TBL), extver(0);
    std::string extname("BEAMS");
    status = 0;
    fits_movnam_hdu(fptr, hdutype, extname.data(), extver, &status);
    if (status) {
        status = 0;
        fits_close_file(fptr, &status);
        return false;
    }
    return true;
}

bool FitsLoader::UseRegionSpectralData(const casacore::IPosition& region_shape, std::mutex& /*image_mutex*/) {
    std::shared_lock lock(_pixel_mutex);
    return (_pixel_fd >= 0) && (_axes.z >= 0) && (region_shape.size() >= 2) && (region_shape(0) * region_shape(1) > 1) && _image &&
           (!_image->imageInfo().hasMultipleBeams() || (_image->imageInfo().getBeamSet().nstokes() <= 1));
}

const std::vector<double>& FitsLoader::ChannelFluxDensityFactors() {
    std::call_once(_channel_flux_density_factors_flag, [&]() {
        const size_t depth = _image_shape(_axes.z);
        _channel_flux_density_factors.assign(depth, DOUBLE_NAN);
        try {
            auto image = GetImage();
            std::vector<double> ones(depth, 1.0), result;
            if (image && ComputeFluxDensityFromSum(*image, ones, ones, result) && (result.size() == depth)) {
                _channel_flux_density_factors = result;
            }
        } catch (const casacore::AipsError& err) {
            spdlog::warn("Cannot compute flux density factors: {}", err.getMesg());
        }
    });
    return _channel_flux_density_factors;
}

bool FitsLoader::GetRegionSpectralData(int region_id, const AxisRange& z_range, int stokes,
    const casacore::ArrayLattice<casacore::Bool>& mask, const casacore::IPosition& origin, std::mutex& /*image_mutex*/,
    std::map<CARTA::StatsType, std::vector<double>>& results, float& progress, const SpectralReadWanted& still_wanted) {
    std::shared_lock pixel_lock(_pixel_mutex);
    const auto& mask_array = mask.asArray();
    const auto mask_shape = mask_array.shape();
    if ((_pixel_fd < 0) || (mask_shape.size() != 2) || (origin.size() < 2) || !mask_array.contiguousStorage()) {
        return false;
    }

    const int width(mask_shape(0)), height(mask_shape(1)), image_width(_image_shape(0));
    off_t first_pixel(0), z_step(0), last_pixel(0);
    if ((width < 1) || (height < 1) || !PixelPosition(origin(0), origin(1), stokes, first_pixel, z_step) ||
        !PixelPosition(origin(0) + width - 1, origin(1) + height - 1, stokes, last_pixel, z_step)) {
        return false;
    }

    const int depth = _image_shape(_axes.z);
    const AxisRange range(z_range.from, z_range.to == ALL_Z ? depth - 1 : z_range.to);
    if ((range.from < 0) || (range.to < range.from) || (range.to >= depth)) {
        return false;
    }
    const size_t channels = range.to - range.from + 1;
    // NaN when the image unit gives no flux density. One factor for all channels, or one for each with a beam per channel.
    const bool channel_beams = _image && _image->imageInfo().hasMultipleBeams();
    const double flux_factor = channel_beams ? DOUBLE_NAN : FluxDensityFactor();
    const double* flux_factors = channel_beams ? ChannelFluxDensityFactors().data() : nullptr;

    const std::vector<int> key = {(int)origin(0), (int)origin(1), width, height, range.from, range.to};
    auto& pace = [&]() -> RegionSpectralPace& {
        std::scoped_lock paces_lock(_region_spectral_paces_mutex);
        return _region_spectral_paces[region_id];
    }();
    std::scoped_lock pace_lock(pace.mutex);
    // An edited region can keep its bounding box, so compare the mask too
    if ((pace.key != key) || !pace.mask.shape().isEqual(mask_shape) ||
        !std::equal(pace.mask.data(), pace.mask.data() + pace.mask.nelements(), mask_array.data())) {
        // Start every stokes again. Otherwise a stokes finished for an earlier region would report a computed stokes as finished.
        pace.key = key;
        pace.mask.assign(mask_array);
        pace.channels_done = 0;
        pace.reads = 0;
        pace.stokes.clear();
    }

    auto [found, added] = pace.stokes.try_emplace(stokes);
    auto& state = found->second;
    if (added) {
        for (const auto stat : {CARTA::StatsType::NumPixels, CARTA::StatsType::NanCount, CARTA::StatsType::Sum, CARTA::StatsType::Mean,
                 CARTA::StatsType::RMS, CARTA::StatsType::Sigma, CARTA::StatsType::SumSq, CARTA::StatsType::Min, CARTA::StatsType::Max,
                 CARTA::StatsType::Extrema, CARTA::StatsType::FluxDensity}) {
            state.stats[stat] = std::vector<double>(channels, DOUBLE_NAN);
        }
    }
    const auto thread = std::this_thread::get_id();
    const long previous_read = state.reads.count(thread) ? state.reads[thread].first : -1;

    // The rows of the bounding box are an image width apart in the file. Read several rows in one read, with the pixels
    // between them, and keep the pixels of the box: a read for each row is much slower, with a cold or a warm file cache.
    // A read has a limit, so that a narrow region in a wide image does not need a buffer as large as its rows.
    const size_t box_pixels = (size_t)width * height;
    const size_t max_read_pixels = 1024 * 1024;
    const int rows_per_read = (width == image_width) ? height : std::clamp((int)(max_read_pixels / image_width), 1, height);
    const size_t read_pixels = (width == image_width) ? 0 : (size_t)(rows_per_read - 1) * image_width + width;
    const casacore::Bool* mask_data = mask_array.data();

    auto& num_pixels = state.stats[CARTA::StatsType::NumPixels];
    auto& nan_count = state.stats[CARTA::StatsType::NanCount];
    auto& sum = state.stats[CARTA::StatsType::Sum];
    auto& mean = state.stats[CARTA::StatsType::Mean];
    auto& rms = state.stats[CARTA::StatsType::RMS];
    auto& sigma = state.stats[CARTA::StatsType::Sigma];
    auto& sum_sq = state.stats[CARTA::StatsType::SumSq];
    auto& min = state.stats[CARTA::StatsType::Min];
    auto& max = state.stats[CARTA::StatsType::Max];
    auto& extrema = state.stats[CARTA::StatsType::Extrema];
    auto& flux_density = state.stats[CARTA::StatsType::FluxDensity];

    // Reads channels [first, first + count) of the range and sets their stats. Each thread has its own buffer.
    auto read_channels = [&](size_t first, size_t count) {
        bool ok(true);
#pragma omp parallel reduction(&& : ok)
        {
            std::vector<uint32_t> buffer(box_pixels), rows(read_pixels);
#pragma omp for schedule(dynamic)
            for (size_t i = 0; i < count; ++i) {
                const size_t z = first + i;
                const off_t box_offset = _pixel_offset + (first_pixel + z_step * (range.from + z)) * sizeof(uint32_t);
                if (width == image_width) {
                    const ssize_t box_bytes = box_pixels * sizeof(uint32_t);
                    ok = ok && (pread(_pixel_fd, buffer.data(), box_bytes, box_offset) == box_bytes);
                } else {
                    for (int row = 0; ok && (row < height); row += rows_per_read) {
                        const int num_rows = std::min(rows_per_read, height - row);
                        const ssize_t read_bytes = ((size_t)(num_rows - 1) * image_width + width) * sizeof(uint32_t);
                        ok = pread(_pixel_fd, rows.data(), read_bytes, box_offset + (off_t)row * image_width * sizeof(uint32_t)) == read_bytes;
                        for (int i = 0; ok && (i < num_rows); ++i) {
                            memcpy(&buffer[(size_t)(row + i) * width], &rows[(size_t)i * image_width], width * sizeof(uint32_t));
                        }
                    }
                }
                if (!ok) {
                    continue;
                }

                // Convert the pixels of the region in place, and count them
                double n(0), nans(0), total(0), total_sq(0);
                double lowest(std::numeric_limits<double>::max()), highest(std::numeric_limits<double>::lowest());
                for (int row = 0; row < height; ++row) {
                    uint32_t* pixels = &buffer[(size_t)row * width];
                    const casacore::Bool* in_region = mask_data + (size_t)row * width;
                    for (int column = 0; column < width; ++column) {
                        if (!in_region[column]) {
                            continue;
                        }
                        uint32_t bits = ntohl(pixels[column]); // FITS is big-endian
                        float pixel;
                        memcpy(&pixel, &bits, sizeof(pixel));
                        memcpy(&pixels[column], &pixel, sizeof(pixel));
                        if (std::isfinite(pixel)) {
                            const double value(pixel);
                            ++n;
                            total += value;
                            total_sq += value * value;
                            lowest = std::min(lowest, value);
                            highest = std::max(highest, value);
                        } else {
                            ++nans;
                        }
                    }
                }

                num_pixels[z] = n;
                nan_count[z] = nans;
                if (n == 0) {
                    // For a channel with no valid pixel, the other stats stay NaN
                    continue;
                }

                // Sigma from the deviations. The formula sum_sq - sum^2 / n loses a small spread about a large mean.
                const double average = total / n;
                double total_sq_deviation(0);
                for (int row = 0; row < height; ++row) {
                    const uint32_t* pixels = &buffer[(size_t)row * width];
                    const casacore::Bool* in_region = mask_data + (size_t)row * width;
                    for (int column = 0; column < width; ++column) {
                        if (in_region[column]) {
                            float pixel;
                            memcpy(&pixel, &pixels[column], sizeof(pixel));
                            if (std::isfinite(pixel)) {
                                total_sq_deviation += (pixel - average) * (pixel - average);
                            }
                        }
                    }
                }

                sum[z] = total;
                sum_sq[z] = total_sq;
                min[z] = lowest;
                max[z] = highest;
                mean[z] = average;
                rms[z] = std::sqrt(total_sq / n);
                sigma[z] = n > 1 ? std::sqrt(total_sq_deviation / (n - 1)) : 0.0;
                extrema[z] = std::abs(lowest) > std::abs(highest) ? lowest : highest;
                flux_density[z] = total * (flux_factors ? flux_factors[range.from + z] : flux_factor);
            }
        }
        return ok;
    };

    if (state.channels_done < channels) {
        // A stokes behind another stokes of the region reads only up to it. It still stops after _region_spectral_time.
        const size_t last = state.channels_done < pace.channels_done ? pace.channels_done : channels;
        const auto deadline = std::chrono::steady_clock::now() + _region_spectral_time;
        // Steps of about TARGET_DELTA_TIME, to stop soon after the deadline or once the profile is not wanted
        size_t step = std::clamp<size_t>(((size_t)1 << 22) / box_pixels, 1, 4096);

        while (state.channels_done < last) {
            const size_t count = std::min(step, last - state.channels_done);
            const auto t_start = std::chrono::steady_clock::now();
            if (!read_channels(state.channels_done, count)) {
                spdlog::warn("Could not read the region spectral profile of a FITS image from its file.");
                return false;
            }
            state.channels_done += count;
            pace.channels_done = std::max(pace.channels_done, state.channels_done);

            if (still_wanted && !still_wanted()) {
                // The finished channels are kept
                return false;
            }

            const auto t_end = std::chrono::steady_clock::now();
            if (t_end >= deadline) {
                break;
            }
            const double dt = std::chrono::duration<double, std::milli>(t_end - t_start).count();
            step = std::clamp(count * TARGET_DELTA_TIME / std::max(dt, 1e-3), 1.0, 65536.0);
        }
    }

    results = state.stats;
    state.reads[thread] = {++pace.reads, state.channels_done};
    size_t done = state.channels_done;
    for (const auto& [other_stokes, other] : pace.stokes) {
        const auto read = other.reads.find(thread);
        if ((read != other.reads.end()) && (read->second.first > previous_read)) {
            done = std::min(done, read->second.second);
        }
    }
    progress = (float)done / channels;
    return true;
}

} // namespace carta
