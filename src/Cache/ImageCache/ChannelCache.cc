/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "ChannelCache.h"

#include "Logger/Logger.h"
#include "Timer/Timer.h"

namespace carta {

void LockWrapper::Unlock() {
    if (_lock) {
        _lock->release();
    }
}

ChannelCache::~ChannelCache() {
    // Prevent further use of the weak loader pointer
    std::unique_lock<std::mutex> ulock(_loader_mutex);
    _loader.reset();
    ulock.unlock();

    // Wait until all data reads are done
    queuing_rw_mutex_scoped cache_lock(&_data_mutex, true);
}

std::shared_ptr<FileLoader> ChannelCache::GetLoader() {
    std::lock_guard<std::mutex> guard(_loader_mutex);
    auto weak_loader = _loader;
    auto loader = weak_loader.lock();
    return loader;
}

bool ChannelCache::Load() {
    auto loader = GetLoader();
    if (!loader) {
        return false;
    }

    // Get write lock
    queuing_rw_mutex_scoped write_lock(&_data_mutex, true);

    // Exit early *after* acquiring lock if the cache has already been loaded by another thread
    if (_valid) {
        return true;
    }

    auto dims = loader->GetDims();

    Timer t;

    if (!_image_data) {
        // Set size
        _size = dims.xy_size;
        // allocate memory for channel cache
        _image_data = MakeSharedAlignedDataPtr<float>(_size);
    }

    bool data_ok(false);

    // Get a channel slice from the loader
    data_ok = loader->GetChannel(_z_index, _stokes_index, _image_data.get());

    if (!data_ok) {
        // TODO how to cleanly include the session ID? Callback?
        // spdlog::error("Session {}: {}", _session_id, "Loading image cache failed.");
        spdlog::error("Loading image cache failed.");
        return false;
    }

    auto dt = t.Elapsed();
    spdlog::performance("Load {}x{} image Z {} pol. {} to cache in {:.3f} ms at {:.3f} MPix/s", dims.width, dims.height, _z_index,
        _stokes_index, dt.ms(), (float)(_size) / dt.us());

    _valid = true;
    return true;
}

void ChannelCache::Reset() {
    // Get write lock
    queuing_rw_mutex_scoped write_lock(&_data_mutex, true);

    // Clear data and invalidate cache
    _size = 0;
    _image_data.reset();
    _valid = false;
}

void ChannelCache::Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index) {
    // Get write lock
    queuing_rw_mutex_scoped write_lock(&_data_mutex, true);

    _z_index = new_z_index;
    _stokes_index = new_stokes_index;
    _valid = false;

    returned_z_index = new_z_index;
    returned_stokes_index = new_stokes_index;
}

void ChannelCache::InvalidateZ(int new_z_index) {
    // Get write lock
    queuing_rw_mutex_scoped write_lock(&_data_mutex, true);

    _z_index = new_z_index;
    _valid = false;
}

void ChannelCache::InvalidateStokes(int new_stokes_index) {
    // Get write lock
    queuing_rw_mutex_scoped write_lock(&_data_mutex, true);

    _stokes_index = new_stokes_index;
    _valid = false;
}

LockPtr ChannelCache::HasChannel(int z_index, int stokes_index) {
    // Without locking, check if cache is valid or try to load it (which needs a write lock)
    if (_valid || Load()) {
        // Create pointer to read lock wrapper
        auto read_lock = std::make_unique<LockWrapper>(&_data_mutex);
        // Now we can check atomically if the required channel is loaded
        if (_valid && z_index == _z_index && stokes_index == _stokes_index) {
            // If yes, we return the lock wrapper pointer
            return read_lock;
        }
        // Otherwise, if the channel changed between locks, the wrapper will be destroyed, and the lock will be released.
    }
    return nullptr;
}

LockPtr ChannelCache::GetChannel(int z_index, int stokes_index, float*& data) {
    // Acquire a wrapper with read lock only if the cache is valid for this z and stokes
    if (auto read_lock = HasChannel(z_index, stokes_index)) {
        // Update the data pointer to the cached channel
        data = _image_data.get();
        // Forward the existing lock wrapper
        return read_lock;
    }

    return nullptr;
}

LockPtr ChannelCache::GetSlice(const StokesSlicer& stokes_slicer, float*& data) {
    auto& z_range = stokes_slicer.stokes_source.z_range;
    if (z_range.from != z_range.to) {
        // This cache only stores single channels
        return nullptr;
    }

    // Get shared pointer to loader
    auto loader = GetLoader();
    if (!loader) {
        return nullptr;
    }

    // Adjust cache shape and slicer for single channel and stokes
    auto cache_shape = loader->GetShape();
    auto slicer_start = stokes_slicer.slicer.start();
    auto slicer_end = stokes_slicer.slicer.end();

    auto axes = loader->GetAxes();

    if (axes.z >= 0) {
        cache_shape(axes.z) = 1;
        slicer_start(axes.z) = 0;
        slicer_end(axes.z) = 0;
    }
    if (axes.stokes >= 0) {
        cache_shape(axes.stokes) = 1;
        slicer_start(axes.stokes) = 0;
        slicer_end(axes.stokes) = 0;
    }

    casacore::Slicer cache_slicer(slicer_start, slicer_end, casacore::Slicer::endIsLast);

    // Wrap channel data in an array
    casacore::Array<float> image_cache_as_array(cache_shape, _image_data.get(), casacore::StorageInitPolicy::SHARE);

    // Acquire a wrapper with read lock only if the cache is valid for this z and stokes
    if (auto read_lock = HasChannel(z_range.from, stokes_slicer.stokes_source.stokes)) {
        // Create a subarray with the slicer and attach it to the lock
        read_lock->_array = image_cache_as_array(cache_slicer);

        // Point data pointer to the start of the subarray
        data = read_lock->_array.data();

        // Forward the lock wrapper
        return read_lock;
    }

    return nullptr;
}

} // namespace carta
