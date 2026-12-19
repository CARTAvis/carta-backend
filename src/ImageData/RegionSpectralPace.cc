/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "RegionSpectralPace.h"

#include <algorithm>
#include <cmath>

#include "Util/Nan.h"

namespace carta {

void RegionSpectralState::SetChannel(std::size_t z, const RegionChannelTotals& totals, double flux_density) {
    const double n = totals.num_pixels;
    stats.at(CARTA::StatsType::NumPixels)[z] = n;
    stats.at(CARTA::StatsType::NanCount)[z] = totals.nan_count;
    if (n == 0.0) {
        return;
    }
    stats.at(CARTA::StatsType::Sum)[z] = totals.sum;
    stats.at(CARTA::StatsType::SumSq)[z] = totals.sum_sq;
    stats.at(CARTA::StatsType::Min)[z] = totals.min;
    stats.at(CARTA::StatsType::Max)[z] = totals.max;
    stats.at(CARTA::StatsType::Mean)[z] = totals.sum / n;
    stats.at(CARTA::StatsType::RMS)[z] = std::sqrt(totals.sum_sq / n);
    // Sigma from the centered moment. The formula sum_sq - sum^2 / n loses a small spread about a large mean.
    stats.at(CARTA::StatsType::Sigma)[z] = n > 1.0 ? std::sqrt(totals.sum_sq_dev / (n - 1.0)) : 0.0;
    stats.at(CARTA::StatsType::Extrema)[z] = std::abs(totals.min) > std::abs(totals.max) ? totals.min : totals.max;
    stats.at(CARTA::StatsType::FluxDensity)[z] = flux_density;
}

bool RegionSpectralPace::IsOf(const RegionSpectralKey& other_key, const casacore::Array<casacore::Bool>& other_mask) const {
    // The key includes the mask shape
    return key == other_key && mask.shape().isEqual(other_mask.shape()) &&
           std::equal(mask.data(), mask.data() + mask.nelements(), other_mask.data());
}

void RegionSpectralPace::Reset(const RegionSpectralKey& other_key, const casacore::Array<casacore::Bool>& other_mask) {
    key = other_key;
    mask.reference(other_mask);
    channels_done = 0;
    reads = 0;
    stokes.clear();
}

RegionSpectralState& RegionSpectralPace::Begin(
    const RegionSpectralKey& call_key, const casacore::Array<casacore::Bool>& call_mask, int stokes_index, std::size_t channels) {
    if (!IsOf(call_key, call_mask)) {
        // Start every stokes again. Otherwise a stokes finished for an earlier key would report a computed stokes as finished.
        Reset(call_key, call_mask);
    }
    auto [found, added] = stokes.try_emplace(stokes_index);
    auto& state = found->second;
    if (added) {
        for (const auto stat : {CARTA::StatsType::NumPixels, CARTA::StatsType::NanCount, CARTA::StatsType::Sum, CARTA::StatsType::Mean,
                 CARTA::StatsType::RMS, CARTA::StatsType::Sigma, CARTA::StatsType::SumSq, CARTA::StatsType::Min, CARTA::StatsType::Max,
                 CARTA::StatsType::Extrema, CARTA::StatsType::FluxDensity}) {
            state.stats[stat] = std::vector<double>(channels, DOUBLE_NAN);
        }
    }
    const auto read = state.reads.find(std::this_thread::get_id());
    state.previous_read = read != state.reads.end() ? read->second.read_index : -1;
    return state;
}

std::size_t RegionSpectralPace::ReadLimit(const RegionSpectralState& state, std::size_t channels) const {
    return state.channels_done < channels_done ? channels_done : channels;
}

void RegionSpectralPace::Advance(const RegionSpectralState& state) {
    channels_done = std::max(channels_done, state.channels_done);
}

float RegionSpectralPace::End(RegionSpectralState& state, std::size_t channels) {
    Advance(state);
    const auto thread = std::this_thread::get_id();
    state.reads[thread] = {++reads, state.channels_done};
    auto done = state.channels_done;
    for (const auto& [other_stokes, other] : stokes) {
        const auto read = other.reads.find(thread);
        if (read != other.reads.end() && read->second.read_index > state.previous_read) {
            done = std::min(done, read->second.channels_done);
        }
    }
    return static_cast<float>(done) / static_cast<float>(channels);
}

std::shared_ptr<RegionSpectralPace> RegionSpectralPaces::Of(int region_id) {
    std::scoped_lock lock(_mutex);
    auto& pace = _paces[region_id];
    if (!pace) {
        pace = std::make_shared<RegionSpectralPace>();
    }
    return pace;
}

void RegionSpectralPaces::Remove(int region_id) {
    std::scoped_lock lock(_mutex);
    if (region_id == ALL_REGIONS) {
        _paces.clear();
    } else {
        _paces.erase(region_id);
    }
}

std::size_t RegionSpectralPaces::Count() {
    std::scoped_lock lock(_mutex);
    return _paces.size();
}

} // namespace carta
