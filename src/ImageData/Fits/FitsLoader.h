/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_FITS_FITSLOADER_H_
#define CARTA_SRC_IMAGEDATA_FITS_FITSLOADER_H_

#include <chrono>
#include <map>
#include <shared_mutex>
#include <thread>

#include <fitsio.h>

#include "../FileLoader.h"

namespace carta {

class FitsLoader : public FileLoader {
public:
    FitsLoader(const std::string& filename, bool is_gz = false, bool is_http = false);
    ~FitsLoader();

    // Reads the pixel of each channel straight from the file, in parallel, for an uncompressed 32-bit float image.
    // Returns false for another image, and the caller then reads image slices.
    bool GetCursorSpectralData(std::vector<float>& data, int stokes, int cursor_x, int count_x, int cursor_y, int count_y,
        std::mutex& image_mutex, const SpectralReadProgress& progress) override;

    // Region spectral profiles of the same images: the loader reads the bounding box of each channel in parallel and
    // calculates the stats. Not for a point, whose stats the region handler takes from the cursor read, and not for an
    // image with a beam per stokes, whose flux density needs the image.
    bool UseRegionSpectralData(const casacore::IPosition& region_shape, std::mutex& image_mutex) override;
    // Reads for about _region_spectral_time, and the next call continues from there. The channels not read yet are NaN.
    bool GetRegionSpectralData(int region_id, const AxisRange& z_range, int stokes, const casacore::ArrayLattice<casacore::Bool>& mask,
        const casacore::IPosition& origin, std::mutex& image_mutex, std::map<CARTA::StatsType, std::vector<double>>& results,
        float& progress, const SpectralReadWanted& still_wanted) override;

private:
    std::string _unzip_file;
    casacore::uInt _hdu_num;
    bool _is_http;

    // Direct access to the pixels of an uncompressed 32-bit float image, for spectral profiles.
    // The file descriptor is -1 when the image has another format.
    int _pixel_fd;
    off_t _pixel_offset;
    std::shared_mutex _pixel_mutex;

    void OpenPixelFile(unsigned int hdu_num);
    void ClosePixelFile();
    // Reads channels [first_z, first_z + num_z) of one pixel. The caller holds _pixel_mutex.
    bool ReadPixelSpectrum(float* data, off_t first_pixel, off_t z_step, int num_z);
    // The offset of pixel (x, y, 0, stokes) from the first pixel, in pixels, and the step between channels.
    // Returns false if the image has no channel axis or the pixel is outside it.
    bool PixelPosition(int x, int y, int stokes, off_t& first_pixel, off_t& z_step);

    // How long one GetRegionSpectralData call reads before it returns
    static constexpr std::chrono::milliseconds _region_spectral_time{250};

    // The stats of one stokes of a region, for the channels read so far
    struct RegionSpectralState {
        std::map<CARTA::StatsType, std::vector<double>> stats;
        size_t channels_done = 0;
        // The latest read of each thread: its number in the region, and the channels done after it
        std::map<std::thread::id, std::pair<long, size_t>> reads;
    };

    // The profiles of one region. A computed stokes reads several stokes in turn and reports one progress, so the
    // progress of a read is that of the slowest stokes that the same thread read since its previous read of this one.
    // The mutex is held for a whole call, so the profiles of one region take turns.
    struct RegionSpectralPace {
        std::mutex mutex;
        // The bounding box, channel range and mask that the stats are for
        std::vector<int> key;
        casacore::Array<casacore::Bool> mask;
        size_t channels_done = 0; // of the stokes that is furthest
        long reads = 0;
        std::map<int, RegionSpectralState> stokes;
    };

    // Flux density of a sum of 1 in each channel, as FluxDensityFactor, for an image with a beam per channel
    const std::vector<double>& ChannelFluxDensityFactors();
    std::vector<double> _channel_flux_density_factors;
    std::once_flag _channel_flux_density_factors_flag;

    std::mutex _region_spectral_paces_mutex;
    std::map<int, RegionSpectralPace> _region_spectral_paces;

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
