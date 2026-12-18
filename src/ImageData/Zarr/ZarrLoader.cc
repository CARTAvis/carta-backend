/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "ZarrLoader.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>

#include <spdlog/spdlog.h>

#include "CartaZarrImage.h"
#include "Util/Image.h"
#include "Util/Nan.h"
#include "ZarrContext.h"

namespace carta {
namespace {

// A cache pool that keeps nothing, so a read does not evict chunks from the shared cache.
// Returns nothing if there is no shared cache, or if the pool cannot be made. Then the read uses the default pool.
std::optional<carta::zarr::CachePool> PoolThatKeepsNothing(const CartaZarrImage& image) {
    const auto* context = image.SharedContext();
    if (ZarrCacheBytes() == 0 || !context) {
        return std::nullopt;
    }
    auto pool = context->CreateCachePool(0);
    if (!pool) {
        spdlog::warn("A spectrum reads through the session's cache: {}", pool.error().message);
        return std::nullopt;
    }
    return *pool;
}

// The cache pool for a spectrum read. If its column of chunks fits in the shared cache, the default pool keeps
// the chunks for the next pixel. Otherwise a pool that keeps nothing is used, because the column would evict its
// own chunks.
std::optional<carta::zarr::CachePool> PoolForSpectrum(const CartaZarrImage& image, std::int64_t x, std::int64_t y, std::int64_t width,
    std::int64_t height, std::int64_t z, std::int64_t depth) {
    const auto cache_bytes = ZarrCacheBytes();
    if (cache_bytes == 0) {
        return std::nullopt;
    }
    const auto chunk = image.ChunkShape();
    // The number of chunks along an axis that [from, from + count) touches
    const auto touched = [](std::int64_t from, std::int64_t count, std::int64_t unit) {
        return static_cast<std::uint64_t>((from + count - 1) / unit - from / unit + 1);
    };
    if (SpectrumKeepsItsChunks(touched(x, width, chunk(0)), touched(y, height, chunk(1)), touched(z, depth, chunk(2)),
            image.ZarrImage().DecodedChunkBytes(), cache_bytes)) {
        return std::nullopt;
    }
    return PoolThatKeepsNothing(image);
}

} // namespace

bool SpectrumKeepsItsChunks(
    std::uint64_t chunks_x, std::uint64_t chunks_y, std::uint64_t chunks_z, std::uint64_t chunk_bytes, std::size_t cache_bytes) {
    // A chunk count that overflows 64 bits does not fit.
    std::uint64_t chunks = 1;
    for (const auto count : {chunks_x, chunks_y, chunks_z}) {
        if (count != 0 && chunks > std::numeric_limits<std::uint64_t>::max() / count) {
            return false;
        }
        chunks *= count;
    }
    // Divide, because chunks * chunk_bytes can overflow.
    return chunk_bytes == 0 || chunks <= cache_bytes / chunk_bytes;
}

ZarrLoader::ZarrLoader(const std::string& filename, ZarrUse use) : FileLoader(filename), _use(use) {}

void ZarrLoader::AllocateImage(const std::string& hdu) {
    if (_image && hdu == _hdu) {
        return;
    }

    auto image = std::make_shared<CartaZarrImage>(_filename, hdu, _use);
    _image = image;
    _hdu = hdu;
    _image_shape = image->shape();
    _num_dims = _image_shape.size();
    _has_pixel_mask = image->hasPixelMask();
    _coord_sys = std::shared_ptr<casacore::CoordinateSystem>(static_cast<casacore::CoordinateSystem*>(image->coordinates().clone()));
    _data_type = image->InternalDataType();
}

bool ZarrLoader::GetCursorSpectralData(std::vector<float>& data, int stokes, int cursor_x, int count_x, int cursor_y, int count_y,
    std::mutex& /*image_mutex*/, const SpectralReadProgress& progress) {
    auto image = std::dynamic_pointer_cast<CartaZarrImage>(_image);
    // One pixel only. For several pixels, the HDF5 loader puts the channel axis fastest.
    if (!image || _num_dims != 4 || count_x != 1 || count_y != 1 || cursor_x < 0 || cursor_y < 0 || stokes < 0 ||
        cursor_x >= _image_shape(0) || cursor_y >= _image_shape(1) || stokes >= _image_shape(3)) {
        return false;
    }
    const auto depth = _image_shape(2);

    const casacore::Slicer section(casacore::IPosition(4, cursor_x, cursor_y, 0, stokes), casacore::IPosition(4, 1, 1, depth, 1));
    // NaN, not zero, for the channels not read yet. The caller sends the buffer before it is full.
    // carta-zarr writes nothing to the buffer while `progress` runs.
    data.assign(static_cast<std::size_t>(depth), FLOAT_NAN);
    casacore::Array<float> destination(section.length(), data.data(), casacore::StorageInitPolicy::SHARE);

    carta::zarr::ReadOptions options;
    options.control.cache_pool = PoolForSpectrum(*image, cursor_x, cursor_y, 1, 1, 0, depth);

    // carta-zarr images are safe to read from several threads, so the image mutex is not held for the read
    const auto read = image->Read(destination, section, options, progress);
    if (!read) {
        if (read.error().code != carta::zarr::ErrorCode::cancelled) {
            spdlog::warn("Could not read the cursor spectrum of a Zarr image: {}", read.error().message);
        }
        data.clear();
        return false;
    }
    return true;
}

// True for a 4-D Zarr image and a region of at least two axes.
// The HDF5 loader chooses between two copies of the pixels, but a Zarr store has only one.
bool ZarrLoader::UseRegionSpectralData(const casacore::IPosition& region_shape, std::mutex& /*image_mutex*/) {
    return std::dynamic_pointer_cast<CartaZarrImage>(_image) != nullptr && _num_dims == 4 && region_shape.size() >= 2;
}

// Reads a region's profile in runs of whole channels. A call returns after _region_spectral_time,
// and the next call continues from there. The channels not read yet are NaN.
bool ZarrLoader::GetRegionSpectralData(int region_id, const AxisRange& z_range, int stokes,
    const casacore::ArrayLattice<casacore::Bool>& mask, const casacore::IPosition& origin, std::mutex& /*image_mutex*/,
    std::map<CARTA::StatsType, std::vector<double>>& results, float& progress, const SpectralReadWanted& still_wanted) {
    auto image = std::dynamic_pointer_cast<CartaZarrImage>(_image);
    if (!image || _num_dims != 4 || stokes < 0 || stokes >= _image_shape(3)) {
        return false;
    }
    const auto& mask_array = mask.asArray();
    const auto mask_shape = mask_array.shape();
    if (mask_shape.size() != 2 || origin.size() < 2 || !mask_array.contiguousStorage()) {
        return false;
    }
    const int depth = _image_shape(2);
    const AxisRange range(z_range.from, z_range.to == ALL_Z ? depth - 1 : z_range.to);
    if (range.from < 0 || range.to < range.from || range.to >= depth) {
        return false;
    }
    const auto channels = static_cast<std::size_t>(range.to - range.from + 1);
    // An image can have a beam for each channel and stokes
    const auto& flux_factors = ChannelFluxDensityFactors(stokes, depth);

    // Holding the pace keeps it while this call reads, if the region is removed meanwhile
    auto pace_holder = _region_spectral_paces.Of(region_id);
    auto& pace = *pace_holder;
    std::scoped_lock lock(pace.mutex);
    // A call that waited for the lock may be for the region before an edit. It must not start the newer profile again.
    if (still_wanted && !still_wanted()) {
        return false;
    }
    auto& state = pace.Begin(RegionSpectralKey(origin, mask_shape, range), mask_array, stokes, channels);

    if (state.channels_done < channels) {
        // A stokes behind another stokes of the region reads only up to it. It still stops after _region_spectral_time.
        const auto last = pace.ReadLimit(state, channels);

        static_assert(sizeof(casacore::Bool) == sizeof(std::uint8_t), "a casacore Bool must be one byte to lend a mask");
        const carta::zarr::RegionMask region{static_cast<std::uint64_t>(origin(0)), static_cast<std::uint64_t>(origin(1)),
            static_cast<std::uint64_t>(mask_shape(0)), static_cast<std::uint64_t>(mask_shape(1)),
            {reinterpret_cast<const std::uint8_t*>(mask_array.data()), static_cast<std::size_t>(mask_array.nelements())}};

        const auto first = state.channels_done;
        carta::zarr::SpectralReduceRequest request;
        request.planes.spectral = {static_cast<std::uint64_t>(range.from) + first, static_cast<std::uint64_t>(last - first), 1};
        request.planes.polarization = static_cast<std::uint64_t>(stokes);
        request.regions = {&region, 1};
        request.statistics = carta::zarr::Statistic::num_pixels | carta::zarr::Statistic::nan_count | carta::zarr::Statistic::sum |
                             carta::zarr::Statistic::sum_sq | carta::zarr::Statistic::min | carta::zarr::Statistic::max |
                             carta::zarr::Statistic::sum_sq_dev;
        request.emit_every_channels = _region_spectral_channels_per_emit;

        carta::zarr::ReadOptions options;
        options.control.cache_pool =
            PoolForSpectrum(*image, origin(0), origin(1), mask_shape(0), mask_shape(1), range.from, static_cast<std::int64_t>(channels));
        // Stop part way through a run once the profile is not wanted. One run can be a whole layer of chunks.
        options.control.cancellation_requested = [&]() { return still_wanted && !still_wanted(); };
        const auto deadline = std::chrono::steady_clock::now() + _region_spectral_time;
        bool paused(false);
        const auto store = [&](const carta::zarr::SpectralBlock& block) {
            if (!block.complete) {
                // Partial sums. The same channels come again, complete.
                return true;
            }
            for (std::uint64_t c = 0; c < block.channel_count; ++c) {
                const auto z = first + static_cast<std::size_t>(block.first_channel + c);
                const auto counted = block.Totals(0, c);
                const double flux_factor = flux_factors[range.from + z];
                state.SetChannel(z,
                    {static_cast<double>(counted.num_pixels), static_cast<double>(counted.nan_count), counted.sum, counted.sum_sq,
                        counted.min, counted.max, counted.sum_sq_dev},
                    counted.sum * flux_factor);
            }
            // carta-zarr hands over the complete blocks in channel order, so the channels before this block are done.
            state.channels_done = first + static_cast<std::size_t>(block.first_channel + block.channel_count);
            if (state.channels_done < last && std::chrono::steady_clock::now() >= deadline) {
                // Hand back what is finished
                paused = true;
                return false;
            }
            return true;
        };
        const auto reduced = image->ZarrImage().ReduceSpectral(request, store, options);
        // carta-zarr reports both stops as cancelled. At the deadline the call returns true. When the profile is not
        // wanted, it returns false. Neither stop logs a warning, and the finished channels are kept.
        if (!reduced && !paused) {
            if (reduced.error().code != carta::zarr::ErrorCode::cancelled) {
                spdlog::warn("Could not reduce a region over the spectrum of a Zarr image: {}", reduced.error().message);
            }
            pace.Advance(state);
            return false;
        }
    }

    results = state.stats;
    progress = pace.End(state, channels);
    return true;
}

void ZarrLoader::RemoveRegionSpectralData(int region_id) {
    _region_spectral_paces.Remove(region_id);
}

} // namespace carta
