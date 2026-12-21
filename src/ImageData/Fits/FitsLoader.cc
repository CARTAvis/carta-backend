/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "FitsLoader.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <omp.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <utility>

#include <casacore/casa/OS/HostInfo.h>
#include <casacore/images/Images/FITSImage.h>

#include "CartaFitsImage.h"
#include "CompressedFits.h"
#include "FitsUtil.h"
#include "ImageStats/StatsCalculator.h"
#include "Util/Casacore.h"
#include "Util/FileSystem.h"

namespace carta {

namespace {
// A pixel of the file, which is big-endian. A 64-bit pixel becomes a 32-bit float, as when casacore reads the image.
template <int PixelBytes>
float FilePixel(const unsigned char* bytes) {
    uint32_t high;
    memcpy(&high, bytes, sizeof(high));
    high = ntohl(high);
    if constexpr (PixelBytes == 4) {
        float value;
        memcpy(&value, &high, sizeof(value));
        return value;
    } else {
        uint32_t low;
        memcpy(&low, bytes + 4, sizeof(low));
        const uint64_t bits = ((uint64_t)high << 32) | ntohl(low);
        double value;
        memcpy(&value, &bits, sizeof(value));
        return static_cast<float>(value);
    }
}

float FilePixel(const unsigned char* bytes, int pixel_bytes) {
    return (pixel_bytes == 8) ? FilePixel<8>(bytes) : FilePixel<4>(bytes);
}

// Reads `count` bytes at `offset`. One pread can read less than asked, such as more than 2 GiB on Linux, or stop on a
// signal, so it reads again until it has all the bytes.
bool ReadFully(int fd, unsigned char* data, size_t count, off_t offset) {
    constexpr size_t max_read = size_t(1) << 30;
    while (count > 0) {
        const ssize_t done = pread(fd, data, std::min(count, max_read), offset);
        if ((done < 0) && (errno == EINTR)) {
            continue;
        }
        if (done <= 0) {
            return false;
        }
        data += done;
        count -= done;
        offset += done;
    }
    return true;
}

// The sums of the pixels of one channel of a region. Each of LANES lanes sums every LANES-th pixel of a row, so that
// the additions do not wait for each other. A box narrower than 8 pixels uses one lane, which costs less for each channel.
template <int LANES>
struct ChannelSums {
    double count[LANES] = {};
    double masked[LANES] = {};
    double sum[LANES] = {};
    double sum_sq[LANES] = {};
    // Sums of the pixels minus `shift`, for the spread
    double shifted[LANES] = {};
    double shifted_sq[LANES] = {};
    double lowest[LANES];
    double highest[LANES];

    ChannelSums() {
        std::fill(lowest, lowest + LANES, std::numeric_limits<double>::infinity());
        std::fill(highest, highest + LANES, -std::numeric_limits<double>::infinity());
    }

    void Add(int lane, float pixel, bool in_region, double shift) {
        const bool valid = in_region && std::isfinite(pixel);
        const double value = valid ? pixel : 0.0;
        const double shifted_value = valid ? value - shift : 0.0;
        count[lane] += valid;
        masked[lane] += in_region;
        sum[lane] += value;
        sum_sq[lane] += value * value;
        shifted[lane] += shifted_value;
        shifted_sq[lane] += shifted_value * shifted_value;
        lowest[lane] = valid ? std::min(lowest[lane], value) : lowest[lane];
        highest[lane] = valid ? std::max(highest[lane], value) : highest[lane];
    }

    // Adds the pixels of columns [first, last] of a row
    void AddRow(const float* pixels, const casacore::Bool* in_region, int first, int last, double shift) {
        int column = first;
        for (; column + LANES - 1 <= last; column += LANES) {
            for (int lane = 0; lane < LANES; ++lane) {
                Add(lane, pixels[column + lane], in_region[column + lane], shift);
            }
        }
        for (; column <= last; ++column) {
            Add(0, pixels[column], in_region[column], shift);
        }
    }

    static double Total(const double* lanes) {
        double total(0);
        for (int lane = 0; lane < LANES; ++lane) {
            total += lanes[lane];
        }
        return total;
    }
};
} // namespace

std::atomic<int> FitsLoader::_io_threads{0};
std::atomic<int> FitsLoader::_region_start_threads{0};

void FitsLoader::SetIoThreads(int fits_io, int omp_threads) {
    _io_threads = (fits_io > 0) ? std::min(fits_io, FITS_MAX_THREADS) : std::min(2 * std::max(1, omp_threads), FITS_MAX_THREADS);
    _region_start_threads = std::min<int>(_io_threads, std::max(1, omp_threads));
}

int FitsLoader::RegionStartThreads() {
    const int threads = _region_start_threads;
    return (threads > 0) ? threads : std::min(IoThreads(), std::max(1, omp_get_max_threads()));
}

int FitsLoader::IoThreads() {
    const int threads = _io_threads;
    return (threads > 0) ? threads : std::min(2 * std::max(1, omp_get_max_threads()), FITS_MAX_THREADS);
}

FitsLoader::FitsLoader(const std::string& filename, bool is_gz, bool is_http)
    : FileLoader(filename, "", is_gz, is_http), _is_http(is_http), _pixel_fd(-1), _pixel_offset(0), _pixel_bytes(4) {}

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
    // an uncompressed local file with 32-bit or 64-bit float pixels and no scaling.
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
        usable = (status == 0) && ((bitpix == FLOAT_IMG) || (bitpix == DOUBLE_IMG)) && (naxis == _image_shape.size());
    }

    if (usable) {
        fits_get_img_sizell(fptr, naxis, naxes.data(), &status);
        for (int i = 0; i < naxis; ++i) {
            usable &= (naxes[i] == _image_shape(i));
        }

        // Missing scale keywords mean no scaling. A keyword that cannot be read leaves the pixels to casacore.
        double bscale(1.0), bzero(0.0);
        for (auto [key, value] : {std::pair{"BSCALE", &bscale}, std::pair{"BZERO", &bzero}}) {
            int key_status(0);
            fits_read_key(fptr, TDOUBLE, key, value, nullptr, &key_status);
            usable &= (key_status == 0) || (key_status == KEY_NO_EXIST);
        }
        usable &= (bscale == 1.0) && (bzero == 0.0);

        fits_get_hduaddrll(fptr, nullptr, &data_start, nullptr, &status);
        usable &= (status == 0);
    }

    status = 0;
    fits_close_file(fptr, &status);

    if (!usable) {
        return;
    }

    // The file must hold all the pixels where cfitsio says they start
    const int pixel_bytes = (bitpix == DOUBLE_IMG) ? 8 : 4;
    const int fd = open(_filename.c_str(), O_RDONLY | O_CLOEXEC);
    struct stat file_stat;
    if ((fd >= 0) && (fstat(fd, &file_stat) == 0) && S_ISREG(file_stat.st_mode) && (data_start >= 0) && (file_stat.st_size >= data_start) &&
        ((uint64_t)(file_stat.st_size - data_start) / pixel_bytes >= (uint64_t)_image_shape.product())) {
        std::unique_lock lock(_pixel_mutex);
        _pixel_fd = fd;
        _pixel_offset = data_start;
        _pixel_bytes = pixel_bytes;
        _pixel_file = {file_stat.st_dev, file_stat.st_ino, file_stat.st_size, file_stat.st_mtime};
    } else if (fd >= 0) {
        close(fd);
    }
}

bool FitsLoader::PixelFileUnchanged() const {
    struct stat file_stat;
    return (stat(_filename.c_str(), &file_stat) == 0) &&
           (PixelFile{file_stat.st_dev, file_stat.st_ino, file_stat.st_size, file_stat.st_mtime} == _pixel_file);
}

bool FitsLoader::ReadPixelSpectrum(float* data, off_t first_pixel, off_t z_step, int num_z, int threads) {
    // Each channel is one small read far from the next, so reads in parallel are faster when the file is not in memory.
    // pread does not move the file position, so threads can share the descriptor.
    bool ok(true);
    threads = std::min(threads, num_z);
#pragma omp parallel for num_threads(threads) reduction(&& : ok) if ((num_z >= 64) && (threads > 1))
    for (int i = 0; i < num_z; ++i) {
        unsigned char bytes[8];
        off_t offset = _pixel_offset + (first_pixel + z_step * i) * _pixel_bytes;
        if (ReadFully(_pixel_fd, bytes, _pixel_bytes, offset)) {
            data[i] = FilePixel(bytes, _pixel_bytes);
        } else {
            ok = false;
        }
    }
    return ok;
}

bool FitsLoader::ReadSlice(float* data, const casacore::Slicer& slicer) {
    std::shared_lock lock(_pixel_mutex);
    const int ndim = _image_shape.size();
    if ((_pixel_fd < 0) || (_axes.x != 0) || (_axes.y != 1) || (slicer.ndim() != ndim) || !PixelFileUnchanged()) {
        return false;
    }

    // One box of one plane, without steps
    const auto start = slicer.start();
    const auto length = slicer.length();
    off_t first_pixel(0), axis_step(1);
    for (int axis = 0; axis < ndim; ++axis) {
        if ((slicer.stride()(axis) != 1) || ((axis > 1) && (length(axis) != 1)) || (start(axis) < 0) ||
            (start(axis) + length(axis) > _image_shape(axis))) {
            return false;
        }
        first_pixel += axis_step * start(axis);
        axis_step *= _image_shape(axis);
    }

    // Each block is about 1 MiB of rows. Rows of the whole width are one read.
    const size_t width = length(0), height = length(1), image_width = _image_shape(0);
    const int pixel_bytes = _pixel_bytes;
    const size_t row_bytes = width * pixel_bytes;
    const size_t block_rows = std::max<size_t>(1, (size_t(1) << 20) / row_bytes);
    const size_t blocks = (height + block_rows - 1) / block_rows;
    const int threads = (int)std::min<size_t>(IoThreads(), blocks);
    bool ok(true);
#pragma omp parallel num_threads(threads) reduction(&& : ok) if (threads > 1)
    {
        std::vector<unsigned char> bytes(block_rows * row_bytes);
#pragma omp for schedule(dynamic)
        for (size_t block = 0; block < blocks; ++block) {
            const size_t first_row = block * block_rows;
            const size_t rows = std::min(block_rows, height - first_row);
            const off_t offset = _pixel_offset + (first_pixel + (off_t)(first_row * image_width)) * pixel_bytes;
            bool read(true);
            if (width == image_width) {
                read = ReadFully(_pixel_fd, bytes.data(), rows * row_bytes, offset);
            } else {
                for (size_t row = 0; read && (row < rows); ++row) {
                    read =
                        ReadFully(_pixel_fd, bytes.data() + row * row_bytes, row_bytes, offset + (off_t)(row * image_width * pixel_bytes));
                }
            }
            if (!read) {
                ok = false;
                continue;
            }
            float* values = data + first_row * width;
            const size_t count = rows * width;
            if (pixel_bytes == 8) {
                for (size_t i = 0; i < count; ++i) {
                    values[i] = FilePixel<8>(bytes.data() + i * 8);
                }
            } else {
                for (size_t i = 0; i < count; ++i) {
                    values[i] = FilePixel<4>(bytes.data() + i * 4);
                }
            }
        }
    }
    return ok;
}

bool FitsLoader::PixelPosition(int x, int y, int stokes, off_t& first_pixel, off_t& z_step) {
    if ((_axes.x != 0) || (_axes.y != 1) || (_axes.z < 0) || ((_axes.stokes < 0) && (stokes != 0))) {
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
    if ((_pixel_fd < 0) || (count_x != 1) || (count_y != 1) || !PixelPosition(cursor_x, cursor_y, stokes, first_pixel, z_step) ||
        !PixelFileUnchanged()) {
        return false;
    }

    // NaN, not zero, for the channels not read yet. The caller sends the buffer before it is full.
    const int depth = _image_shape(_axes.z);
    data.assign(depth, FLOAT_NAN);

    // Read in steps of about TARGET_DELTA_TIME, so that the caller can send partial profiles and stop the read
    int step = progress ? std::min(depth, 1024) : depth;
    _cursor_threads.Begin(_pixel_bytes);
    for (int z = 0; z < depth;) {
        int num_z = std::min(step, depth - z);
        // All the threads at first, as each channel is a small read far from the next. Fewer than 64 channels are read by
        // one thread.
        const int threads = _cursor_threads.Threads(IoThreads(), IoThreads(), (num_z >= 64) ? num_z : 1);
        auto t_start = std::chrono::steady_clock::now();
        if (!ReadPixelSpectrum(data.data() + z, first_pixel + z_step * z, z_step, num_z, threads)) {
            spdlog::warn("Could not read the cursor spectrum of a FITS image from its file.");
            data.clear();
            return false;
        }
        auto dt = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_start).count();
        _cursor_threads.Report(threads, (double)num_z * _pixel_bytes, dt);

        z += num_z;
        if (progress && !progress(z, depth)) {
            data.clear();
            return false;
        }

        if (z == depth) {
            break;
        }
        // The first step was all the channels up to 1024, so the depth is more than 1024 here
        dt = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_start).count();
        step = std::clamp(num_z * (double)TARGET_DELTA_TIME / std::max(dt, 1e-3), 64.0, (double)depth);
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
    return (_pixel_fd >= 0) && (_axes.x == 0) && (_axes.y == 1) && (_axes.z >= 0) && (region_shape.size() >= 2) && _image &&
           PixelFileUnchanged();
}

bool FitsLoader::GetRegionSpectralData(int region_id, const AxisRange& z_range, int stokes,
    const casacore::ArrayLattice<casacore::Bool>& mask, const casacore::IPosition& origin, std::mutex& /*image_mutex*/,
    std::map<CARTA::StatsType, std::vector<double>>& results, float& progress, const SpectralReadWanted& still_wanted) {
    std::shared_lock pixel_lock(_pixel_mutex);
    const auto& mask_array = mask.asArray();
    const auto mask_shape = mask_array.shape();
    if ((_pixel_fd < 0) || (mask_shape.size() != 2) || (origin.size() < 2) || !mask_array.contiguousStorage() || !PixelFileUnchanged()) {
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
    const double* flux_factors = channel_beams ? ChannelFluxDensityFactors(stokes, depth).data() : nullptr;

    // Holding the pace keeps it while this call reads, if the region is removed meanwhile
    auto pace_holder = _region_spectral_paces.Of(region_id);
    auto& pace = *pace_holder;
    std::scoped_lock pace_lock(pace.mutex);
    // A call that waited for the lock may be for the region before an edit. It must not start the newer profile again.
    if (still_wanted && !still_wanted()) {
        return false;
    }
    auto& state = pace.Begin(RegionSpectralKey(origin, mask_shape, range), mask_array, stokes, channels);

    // The rows of the bounding box are an image width apart in the file. Read several rows in one read, with the pixels
    // between them, and keep the pixels of the box: a read for each row is much slower, with a cold or a warm file cache.
    // A read has a limit, so that a narrow region in a wide image does not need a buffer as large as its rows.
    const size_t pixel_bytes = _pixel_bytes;
    const size_t max_read_bytes = 4 << 20;
    const int rows_per_read = std::clamp((int)(max_read_bytes / (image_width * pixel_bytes)), 1, height);
    const size_t read_bytes_max = ((size_t)(rows_per_read - 1) * image_width + width) * pixel_bytes;
    // The bytes that one channel reads, with the pixels between the rows of a narrow region in a wide image
    const size_t channel_bytes = ((size_t)(height - 1) * image_width + width) * pixel_bytes;
    const casacore::Bool* mask_data = mask_array.data();

    // The first and the last column of each row that are in the region. A row with none has first > last.
    std::vector<std::pair<int, int>> spans(height, {width, -1});
    for (int row = 0; row < height; ++row) {
        const casacore::Bool* in_region = mask_data + (size_t)row * width;
        for (int column = 0; column < width; ++column) {
            if (in_region[column]) {
                spans[row].first = std::min(spans[row].first, column);
                spans[row].second = column;
            }
        }
    }

    // The buffers of each thread, by OpenMP thread number: the rows that one read gives, and the pixels of one row. They
    // are kept for the whole call, and not set to zero.
    const int max_threads = IoThreads();
    std::vector<std::unique_ptr<unsigned char[]>> thread_rows(max_threads);
    std::vector<std::unique_ptr<float[]>> thread_values(max_threads);

    // Reads channel z of the range with the buffers of a thread, and sets its stats
    auto read_channel = [&](size_t z, unsigned char* rows, float* values, auto sums) {
        bool ok(true);
        const off_t box_offset = _pixel_offset + (first_pixel + z_step * (range.from + z)) * pixel_bytes;
        // The spread is summed about the first valid pixel, because sum_sq - sum^2 / n loses a small spread about a
        // large mean. As that pixel is one of the pixels, the loss is at most that of a sum of n numbers.
        double shift(DOUBLE_NAN);
        for (int row = 0; ok && (row < height); row += rows_per_read) {
            const int num_rows = std::min(rows_per_read, height - row);
            const size_t read_bytes = ((size_t)(num_rows - 1) * image_width + width) * pixel_bytes;
            ok = ReadFully(_pixel_fd, rows, read_bytes, box_offset + (off_t)row * image_width * pixel_bytes);
            for (int row_read = 0; ok && (row_read < num_rows); ++row_read) {
                // Decode and sum only the pixels of the row that are in the region
                const auto [first_column, last_column] = spans[row + row_read];
                const unsigned char* bytes = &rows[(size_t)row_read * image_width * pixel_bytes];
                const casacore::Bool* in_region = mask_data + (size_t)(row + row_read) * width;
                for (int column = first_column; column <= last_column; ++column) {
                    values[column] = (pixel_bytes == 8) ? FilePixel<8>(bytes + column * 8) : FilePixel<4>(bytes + column * 4);
                }
                for (int column = first_column; std::isnan(shift) && (column <= last_column); ++column) {
                    if (in_region[column] && std::isfinite(values[column])) {
                        shift = values[column];
                    }
                }
                sums.AddRow(values, in_region, first_column, last_column, std::isnan(shift) ? 0.0 : shift);
            }
        }
        if (!ok) {
            return false;
        }

        const double n = sums.Total(sums.count);
        const double nans = sums.Total(sums.masked) - n;
        if (n == 0) {
            state.SetChannel(z, {0, nans, 0, 0, 0, 0, 0}, DOUBLE_NAN);
            return true;
        }

        const double total = sums.Total(sums.sum);
        const double total_sq = sums.Total(sums.sum_sq);
        const double lowest = *std::min_element(sums.lowest, std::end(sums.lowest));
        const double highest = *std::max_element(sums.highest, std::end(sums.highest));
        const double shifted = sums.Total(sums.shifted);
        const double shifted_sq = sums.Total(sums.shifted_sq);
        // Not below zero, which rounding could give for a very large region
        const double total_sq_deviation = std::max(0.0, shifted_sq - shifted * shifted / n);

        state.SetChannel(z, {n, nans, total, total_sq, lowest, highest, total_sq_deviation},
            total * (flux_factors ? flux_factors[range.from + z] : flux_factor));
        return true;
    };

    // Reads channels [first, first + count) of the range with `threads` threads, and sets their stats
    auto read_channels = [&](size_t first, size_t count, int threads) {
        bool ok(true);
        // A thread takes about 64 KiB of reads at a time, as threads that take one small channel at a time mostly wait for
        // each other
        const size_t chunk = std::max<size_t>(1, (64 << 10) / channel_bytes);
#pragma omp parallel num_threads(threads) reduction(&& : ok)
        {
            // If a buffer cannot be allocated, the read fails. No exception leaves the parallel block, because that
            // would end the program.
            const int thread = omp_get_thread_num();
            try {
                if (!thread_rows[thread]) {
                    thread_rows[thread].reset(new unsigned char[read_bytes_max]);
                }
                if (!thread_values[thread]) {
                    thread_values[thread].reset(new float[width]);
                }
            } catch (const std::bad_alloc&) {
                ok = false;
            }
            unsigned char* rows = thread_rows[thread].get();
            float* values = thread_values[thread].get();
#pragma omp for schedule(dynamic, chunk)
            for (size_t i = 0; i < count; ++i) {
                if (!ok) {
                    continue;
                }
                const size_t z = first + i;
                ok = (width >= 8) ? read_channel(z, rows, values, ChannelSums<8>()) : read_channel(z, rows, values, ChannelSums<1>());
            }
        }
        return ok;
    };

    if (state.channels_done < channels) {
        // A stokes behind another stokes of the region reads only up to it. It still stops after _region_spectral_time.
        const size_t last = pace.ReadLimit(state, channels);
        const auto deadline = std::chrono::steady_clock::now() + _region_spectral_time;
        // Steps of about TARGET_DELTA_TIME, to stop soon after the deadline or once the profile is not wanted. The first
        // step reads about 16 MiB.
        size_t step = std::clamp<size_t>(((size_t)1 << 24) / channel_bytes, 1, 4096);
        _region_threads.Begin(channel_bytes);

        while (state.channels_done < last) {
            const size_t count = std::min(step, last - state.channels_done);
            // The OpenMP thread count at first. Fewer may be faster, such as for a small box in a cached file, which takes about a
            // microsecond for each channel: then many threads mostly wait for each other.
            const int threads = _region_threads.Threads(RegionStartThreads(), max_threads, (int)std::min<size_t>(count, max_threads));
            const auto t_start = std::chrono::steady_clock::now();
            if (!read_channels(state.channels_done, count, threads)) {
                spdlog::warn("Could not read the region spectral profile of a FITS image from its file.");
                return false;
            }
            state.channels_done += count;
            pace.Advance(state);

            if (still_wanted && !still_wanted()) {
                // The finished channels are kept
                return false;
            }

            const auto t_end = std::chrono::steady_clock::now();
            const double dt = std::chrono::duration<double, std::milli>(t_end - t_start).count();
            _region_threads.Report(threads, (double)count * channel_bytes, dt);
            if (t_end >= deadline) {
                break;
            }
            step = std::clamp(count * TARGET_DELTA_TIME / std::max(dt, 1e-3), 1.0, 65536.0);
        }
    }

    results = state.stats;
    progress = pace.End(state, channels);
    return true;
}

void FitsLoader::RemoveRegionSpectralData(int region_id) {
    _region_spectral_paces.Remove(region_id);
}

} // namespace carta
