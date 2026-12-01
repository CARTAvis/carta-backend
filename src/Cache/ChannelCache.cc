/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "ChannelCache.h"

#include "Logger/Logger.h"
#include "Timer/Timer.h"

namespace carta {
    
float* SharedChannelData::Get() {
    return _cache->_image_data.get();
}
    
size_t SharedChannelData::Size() {
    return _cache->_size;
}
    
void SharedChannelData::Unlock() {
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
    queuing_rw_mutex_scoped cache_lock(&_data_mutex, true);

    // Exit early *after* acquiring lock if the cache has already been loaded by another thread
    if (_valid) {
        return true;
    }

    auto dims = loader->GetDims();

    Timer t;

    if (_image_data == nullptr) {
        // Set size
        // TODO can't currently do this in the frame constructor initializer list because loader only calculates dims in the frame constructor body
        _size = dims.xy_size;
        // allocate memory for channel cache
        _image_data = MakeSharedAlignedDataPtr<float>(_size);
    }

    bool data_ok(false);

    StokesSlicer stokes_slicer = loader->GetImageSlicer(AxisRange(_z_index), _stokes_index);
    data_ok = loader->GetSlice(stokes_slicer, _image_data.get());
    loader->CloseImageIfUpdated();

    if (!data_ok) {
        // TODO how to cleanly include the session ID? Callback?
        // spdlog::error("Session {}: {}", _session_id, "Loading image cache failed.");
        spdlog::error("Loading image cache failed.");
        return false;
    }

    auto dt = t.Elapsed();
    spdlog::performance("Load {}x{} image Z {} pol. {} to cache in {:.3f} ms at {:.3f} MPix/s", dims.width, dims.height, _z_index, _stokes_index, dt.ms(), (float)(_size) / dt.us());

    _valid = true;
    return true;
}

void ChannelCache::SetChannel(int new_z_index, int new_stokes_index, int& frame_z_index, int& frame_stokes_index) {
    // Get write lock
    queuing_rw_mutex_scoped cache_lock(&_data_mutex, true);

    _z_index = new_z_index;
    _stokes_index = new_stokes_index;
    _valid = false;

    frame_z_index = new_z_index;
    frame_stokes_index = frame_stokes_index;
}

std::shared_ptr<SharedChannelData> ChannelCache::ChannelData(int z_index, int stokes_index, bool load) {
    // Without locking, check if cache is valid or (optionally) try to load it (which needs a write lock)
    if (_valid || load && Load()) {
        // This wrapper acquires a read lock on creation
        auto wrapper_ptr = std::make_shared<SharedChannelData>(shared_from_this());
        // Now we can check atomically if the required channel is loaded 
        if (_valid && z_index == _z_index && stokes_index == _stokes_index) {
            // If yes, we return the wrapper
            return wrapper_ptr;
        }
        // Otherwise, if the channel changed between locks, the wrapper will be destroyed, and the lock will be released.
    }
    return nullptr;
}

bool ChannelCache::GetSlice(const StokesSlicer& stokes_slicer, float* data) {
    auto& z_range = stokes_slicer.stokes_source.z_range;
    if (z_range.from != z_range.to) {
        // This cache only stores single channels
        return false;
    }

    // Get shared pointer to loader
    auto loader = GetLoader();
    if (!loader) {
        return false;
    }
    
    // Get struct with channel data and read lock
    auto channel_data = ChannelData(z_range.from, stokes_slicer.stokes_source.stokes);
    if (!channel_data) {
        return false;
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
    
    // TODO make a function for this in Util
    
    // Wrap slice data destination in an array
    casacore::Array<float> data_as_array(stokes_slicer.slicer.length(), data, casacore::StorageInitPolicy::SHARE);
    
    // Wrap cache data in an array
    casacore::Array<float> image_cache_as_array(cache_shape, channel_data->Get(), casacore::StorageInitPolicy::SHARE);

    // Fill the slice data
    data_as_array = image_cache_as_array(cache_slicer);
    
    return true;
}

} // namespace carta
