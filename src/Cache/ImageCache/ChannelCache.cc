/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "ChannelCache.h"

#include <atomic>

#include "Logger/Logger.h"
#include "Timer/Timer.h"

namespace carta {

bool ChannelCache::Load(int z_index, int stokes_index) {
    auto loader = _loader.lock();
    if (!loader) {
        return false;
    }

    std::lock_guard<std::mutex> guard(_mutex);

    if (UnlockedHasChannel(z_index, stokes_index)) {
        return true;
    }

    Timer t;

    auto dims = loader->GetDims();

    // Do not overwrite data that a reader still holds
    if (!_image_data || _image_data.use_count() > 1) {
        try {
            _image_data = MakeSharedAlignedDataPtr<float>(dims.xy_size);
        } catch (const std::bad_alloc&) {
            spdlog::error("Not enough memory for the image cache.");
            return false;
        }
    }

    _valid = false;
    _z_index = z_index;
    _stokes_index = stokes_index;

    // See the last reads of a holder in another thread before overwriting the data, because use_count does not synchronize
    std::atomic_thread_fence(std::memory_order_acquire);

    if (!loader->GetChannel(z_index, stokes_index, _image_data.get())) {
        // TODO how to cleanly include the session ID? Callback?
        spdlog::error("Loading image cache failed.");
        return false;
    }

    auto dt = t.Elapsed();
    spdlog::performance("Load {}x{} image Z {} pol. {} to cache in {:.3f} ms at {:.3f} MPix/s", dims.width, dims.height, z_index,
        stokes_index, dt.ms(), (float)(dims.xy_size) / dt.us());

    _valid = true;
    return true;
}

void ChannelCache::Reset() {
    std::lock_guard<std::mutex> guard(_mutex);
    _image_data.reset();
    _valid = false;
}

bool ChannelCache::UnlockedHasChannel(int z_index, int stokes_index) const {
    return _valid && z_index == _z_index && stokes_index == _stokes_index;
}

bool ChannelCache::HasChannel(int z_index, int stokes_index) {
    std::lock_guard<std::mutex> guard(_mutex);
    return UnlockedHasChannel(z_index, stokes_index);
}

SharedAlignedDataPtr<float> ChannelCache::GetChannel(int z_index, int stokes_index) {
    std::lock_guard<std::mutex> guard(_mutex);
    if (UnlockedHasChannel(z_index, stokes_index)) {
        return _image_data;
    }
    return nullptr;
}

bool ChannelCache::GetSlice(const StokesSlicer& stokes_slicer, float* data) {
    auto& z_range = stokes_slicer.stokes_source.z_range;
    if (z_range.from != z_range.to) {
        // This cache only stores single channels
        return false;
    }

    auto channel = GetChannel(z_range.from, stokes_slicer.stokes_source.stokes);
    auto loader = _loader.lock();
    if (!channel || !loader) {
        return false;
    }

    // Adjust cache shape and slicer for single channel and stokes
    auto cache_shape = loader->GetShape();
    auto slicer_start = stokes_slicer.slicer.start();
    auto slicer_end = stokes_slicer.slicer.end();

    auto axes = loader->GetAxes();

    for (int axis : {axes.z, axes.stokes}) {
        if (axis >= 0) {
            cache_shape(axis) = 1;
        }
        SetSlicerAxis(slicer_start, slicer_end, axis, AxisRange(0));
    }

    casacore::Slicer cache_slicer(slicer_start, slicer_end, stokes_slicer.slicer.stride(), casacore::Slicer::endIsLast);

    // Wrap destination buffer in an array
    casacore::Array<float> data_as_array(cache_slicer.length(), data, casacore::StorageInitPolicy::SHARE);

    // Wrap channel data in an array
    casacore::Array<float> image_cache_as_array(cache_shape, channel.get(), casacore::StorageInitPolicy::SHARE);

    data_as_array = image_cache_as_array(cache_slicer);
    return true;
}

} // namespace carta
