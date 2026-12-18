/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_ZARR_ZARRLOADER_H_
#define CARTA_SRC_IMAGEDATA_ZARR_ZARRLOADER_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "../FileLoader.h"
#include "../RegionSpectralPace.h"
#include "Util/Image.h"
#include "ZarrStores.h"

namespace carta {

// Returns true if a column of `chunks_x` by `chunks_y` by `chunks_z` chunks, each of `chunk_bytes`,
// fits in a cache of `cache_bytes`.
bool SpectrumKeepsItsChunks(
    std::uint64_t chunks_x, std::uint64_t chunks_y, std::uint64_t chunks_z, std::uint64_t chunk_bytes, std::size_t cache_bytes);

class ZarrLoader : public FileLoader {
public:
    explicit ZarrLoader(const std::string& filename, ZarrUse use = ZarrUse::display);

    // Reads the spectrum of one pixel. Returns false for several pixels, for a pixel or stokes outside the image,
    // and for a failed or stopped read.
    bool GetCursorSpectralData(std::vector<float>& data, int stokes, int cursor_x, int count_x, int cursor_y, int count_y,
        std::mutex& image_mutex, const SpectralReadProgress& progress) override;
    bool UseRegionSpectralData(const casacore::IPosition& region_shape, std::mutex& image_mutex) override;
    bool GetRegionSpectralData(int region_id, const AxisRange& z_range, int stokes, const casacore::ArrayLattice<casacore::Bool>& mask,
        const casacore::IPosition& origin, std::mutex& image_mutex, std::map<CARTA::StatsType, std::vector<double>>& results,
        float& progress, const SpectralReadWanted& still_wanted) override;
    void RemoveRegionSpectralData(int region_id) override;

protected:
    void AllocateImage(const std::string& hdu) override;

    // How long one GetRegionSpectralData call reads before it returns. It matches the region handler's interval.
    // A shorter time does not help. With calls of 50 ms, profiles took up to twice as long.
    // _region_spectral_channels_per_emit is how many channels carta-zarr finishes at a time. Zero lets carta-zarr choose.
    // Both are protected, so that a test can change them.
    std::chrono::milliseconds _region_spectral_time{TARGET_PARTIAL_REGION_TIME};
    std::uint32_t _region_spectral_channels_per_emit = 0;
    // How far the profile of each region has got. It is protected, so that a test can count the paces.
    RegionSpectralPaces _region_spectral_paces;

private:
    ZarrUse _use;
};

} // namespace carta

#endif // CARTA_SRC_IMAGEDATA_ZARR_ZARRLOADER_H_
