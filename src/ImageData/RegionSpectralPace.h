/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_REGIONSPECTRALPACE_H_
#define CARTA_SRC_IMAGEDATA_REGIONSPECTRALPACE_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <casacore/casa/Arrays/Array.h>
#include <casacore/casa/Arrays/IPosition.h>

#include <carta-protobuf/enums.pb.h>

#include "Util/Image.h"
#include "Util/Key.h"

namespace carta {

// For a loader that reads the spectral profile of a region itself, over several GetRegionSpectralData calls.

// The key of a profile is the region's bounding box and the channel range. A new key or a new mask starts the
// profile again. The pace keeps the mask to compare, because an edited region can keep its bounding box.
struct RegionSpectralKey : public Key<int, int, std::int64_t, std::int64_t, std::int64_t, std::int64_t> {
    RegionSpectralKey() {}
    RegionSpectralKey(const casacore::IPosition& origin, const casacore::IPosition& mask_shape, const AxisRange& range)
        : Key({range.from, range.to, mask_shape(0), mask_shape(1), origin(0), origin(1)}) {}
};

// What a loader counts over the pixels of a region in one channel. The pixels that are not finite count only in
// nan_count. sum_sq_dev is the sum of the squared deviations from the mean.
struct RegionChannelTotals {
    double num_pixels = 0;
    double nan_count = 0;
    double sum = 0;
    double sum_sq = 0;
    double min = 0;
    double max = 0;
    double sum_sq_dev = 0;
};

// The progress and statistics of one stokes of a region's profile
struct RegionSpectralState {
    std::size_t channels_done = 0;
    std::map<CARTA::StatsType, std::vector<double>> stats;
    // The last read of this stokes by each thread, for the progress
    struct Read {
        std::int64_t read_index = -1;
        std::size_t channels_done = 0;
    };
    std::map<std::thread::id, Read> reads;
    // The read index of the calling thread's read before this call. RegionSpectralPace::Begin sets it.
    std::int64_t previous_read = -1;

    // Sets the statistics of channel `z` of the range from `totals`. For a channel with no valid pixel, all but
    // NumPixels and NanCount stay NaN. `flux_density` is the flux density of the channel.
    // One thread calls this, for the channels of each block in order.
    void SetChannel(std::size_t z, const RegionChannelTotals& totals, double flux_density);
};

// How far the profiles of one region have got, across all stokes.
// A computed stokes, such as Plinear, reads several stokes in turn and reports one progress. So a stokes reads
// no further than the furthest one, and every call stops after a time that the loader sets. A call's progress is the
// smallest among this stokes and the stokes that this thread read since it last read this one.
// A loader holds the mutex for a whole call, so the profiles of one region take turns. Other regions do not wait.
struct RegionSpectralPace {
    std::mutex mutex;
    RegionSpectralKey key;
    // The mask that the profile is of. It shares the caller's storage, so it costs no copy.
    casacore::Array<casacore::Bool> mask;
    std::size_t channels_done = 0;
    std::int64_t reads = 0;
    // The state of each stokes, by stokes index
    std::map<int, RegionSpectralState> stokes;

    // Whether the profile is of `other_key` and `other_mask`. Both masks must have contiguous storage.
    bool IsOf(const RegionSpectralKey& other_key, const casacore::Array<casacore::Bool>& other_mask) const;
    // Starts every stokes of the region again, for `other_key` and `other_mask`
    void Reset(const RegionSpectralKey& other_key, const casacore::Array<casacore::Bool>& other_mask);

    // Starts a call for `stokes_index`: starts the region again when the key or the mask is new, and returns the
    // state of the stokes. A new state has NaN for each of `channels` channels.
    RegionSpectralState& Begin(
        const RegionSpectralKey& call_key, const casacore::Array<casacore::Bool>& call_mask, int stokes_index, std::size_t channels);
    // The channel that this call reads up to, not included: the furthest stokes for a stokes behind it, else all
    std::size_t ReadLimit(const RegionSpectralState& state, std::size_t channels) const;
    // Notes how far the stokes has read. Call it after each part of a read, so that a read that stops keeps its place.
    void Advance(const RegionSpectralState& state);
    // Ends a call that keeps its results: notes this thread's read and returns the progress of the call, from 0 to 1
    float End(RegionSpectralState& state, std::size_t channels);
};

// The pace of each region of an image, by region id
class RegionSpectralPaces {
public:
    // Finds or adds the pace of a region
    std::shared_ptr<RegionSpectralPace> Of(int region_id);
    // Removes the pace of a region, or of all regions for ALL_REGIONS. A read that has the pace keeps it until it ends.
    void Remove(int region_id);
    // The number of regions with a pace
    std::size_t Count();

private:
    // Held only while finding, adding or removing a pace
    std::mutex _mutex;
    std::map<int, std::shared_ptr<RegionSpectralPace>> _paces;
};

} // namespace carta

#endif // CARTA_SRC_IMAGEDATA_REGIONSPECTRALPACE_H_
