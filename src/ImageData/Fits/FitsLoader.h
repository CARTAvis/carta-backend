/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_FITS_FITSLOADER_H_
#define CARTA_SRC_IMAGEDATA_FITS_FITSLOADER_H_

#include <sys/types.h>

#include <atomic>
#include <chrono>
#include <shared_mutex>
#include <tuple>

#include <fitsio.h>

#include "../FileLoader.h"
#include "../RegionSpectralPace.h"
#include "ReadThreadTuner.h"

namespace carta {

// The largest number of threads that the fits_io setting may ask for
constexpr int FITS_MAX_THREADS = 256;

class FitsLoader : public FileLoader {
public:
    FitsLoader(const std::string& filename, bool is_gz = false, bool is_http = false);
    ~FitsLoader();

    // Sets the most threads that read a FITS file at once, from the fits_io setting. Zero or less gives 2 * omp_threads,
    // because a thread that waits for a read uses no CPU. A count above FITS_MAX_THREADS is capped.
    static void SetIoThreads(int fits_io, int omp_threads);
    static int IoThreads();
    // The threads that a region read starts with: the OpenMP thread count, or fits_io if that is less. More threads
    // mostly cost CPU time there, as each read is large.
    static int RegionStartThreads();

    // Reads the pixel of each channel straight from the file, in parallel, for an uncompressed 32-bit or 64-bit float
    // image whose first two axes are the render axes. Returns false for another image, and the caller then reads image slices.
    bool GetCursorSpectralData(std::vector<float>& data, int stokes, int cursor_x, int count_x, int cursor_y, int count_y,
        std::mutex& image_mutex, const SpectralReadProgress& progress) override;

    // Region spectral profiles of the same images: the loader reads the bounding box of each channel in parallel and
    // calculates the stats. A region of one pixel is read here too, so that its squares are doubles as for larger regions.
    bool UseRegionSpectralData(const casacore::IPosition& region_shape, std::mutex& image_mutex) override;
    // Reads for about _region_spectral_time, and the next call continues from there. The channels not read yet are NaN.
    bool GetRegionSpectralData(int region_id, const AxisRange& z_range, int stokes, const casacore::ArrayLattice<casacore::Bool>& mask,
        const casacore::IPosition& origin, std::mutex& image_mutex, std::map<CARTA::StatsType, std::vector<double>>& results,
        float& progress, const SpectralReadWanted& still_wanted) override;
    void RemoveRegionSpectralData(int region_id) override;
    // Reads a box of one plane of the same images, in blocks of rows in parallel. A plane of a few MB is read about 6
    // times faster than through casacore, which reads it in tiles on one thread.
    bool ReadSlice(float* data, const casacore::Slicer& slicer) override;

protected:
    // How far the profile of each region has got. It is protected, so that a test can count the paces.
    RegionSpectralPaces _region_spectral_paces;
    // How long one GetRegionSpectralData call reads before it returns. It is protected, so that a test can shorten it.
    std::chrono::milliseconds _region_spectral_time{250};

private:
    std::string _unzip_file;
    casacore::uInt _hdu_num;
    bool _is_http;

    // Direct access to the pixels of an uncompressed 32-bit or 64-bit float image, for spectral profiles and planes.
    // The file descriptor is -1 when the image has another format.
    int _pixel_fd;
    off_t _pixel_offset;
    // 4 or 8
    int _pixel_bytes;
    std::shared_mutex _pixel_mutex;
    // The device, inode, size and modification time of the file that the descriptor reads
    using PixelFile = std::tuple<dev_t, ino_t, off_t, time_t>;
    PixelFile _pixel_file;
    // The most threads that read a file at once. Zero until SetIoThreads.
    static std::atomic<int> _io_threads;
    static std::atomic<int> _region_start_threads;
    // The threads that read this file, for the cursor and for regions, which read differently
    ReadThreadTuner _cursor_threads;
    ReadThreadTuner _region_threads;

    void OpenPixelFile(unsigned int hdu_num);
    void ClosePixelFile();
    // Whether the path still names the file that the descriptor reads. casacore opens the image again by its path when
    // the file changes. Then the loader leaves the profiles to the image.
    bool PixelFileUnchanged() const;
    // Reads channels [first_z, first_z + num_z) of one pixel with `threads` threads. The caller holds _pixel_mutex.
    bool ReadPixelSpectrum(float* data, off_t first_pixel, off_t z_step, int num_z, int threads);
    // The offset of pixel (x, y, 0, stokes) from the first pixel, in pixels, and the step between channels.
    // Returns false if the image has no channel axis or the pixel is outside it.
    bool PixelPosition(int x, int y, int stokes, off_t& first_pixel, off_t& z_step);

    void AllocateImage(const std::string& hdu) override;
    int GetNumImageHeaders(unsigned int hdu_num, std::string& error);

    // Image beam headers/table - casacore workarounds
    void ResetImageBeam(unsigned int hdu_num);
    bool HasBeamsTable();
    bool HasBeamHeaders(unsigned int hdu_num);
    bool GetLastHistoryBeam(unsigned int hdu_num, casacore::Quantity& major, casacore::Quantity& minor, casacore::Quantity& pa);
    bool Is64BitBeamsTable();

    bool OpenHdu(unsigned int hdu_num, fitsfile*& fptr, int& hdu_type);
    bool OpenBeamsTable(fitsfile*& fptr);
};

} // namespace carta

#endif // CARTA_SRC_IMAGEDATA_FITS_FITSLOADER_H_
