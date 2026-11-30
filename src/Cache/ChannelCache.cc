/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "ChannelCache.h"

namespace carta {
    
float* SharedChannelData::GetData() {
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

bool ChannelCache::Load() {
    bool write_lock(true);
    queuing_rw_mutex_scoped cache_lock(&_mutex, write_lock);
    
    // Acquire pointer to loader -- we're inside the cache write lock, so accessing the weak_ptr instance like this should be thread-safe.
    std::shared_ptr<FileLoader> loader = _loader.lock();
    if (!loader) {
        return false;
    }

    // Exit early *after* acquiring lock if the cache has already been loaded by another thread
    if (_valid) {
        return true;
    }

    Timer t;

    if (_image_data == nullptr) {
        // Set size
        // TODO can't currently do this in the frame constructor initializer list because loader only calculates dims in the frame constructor body
        _size = loader.GetDims().xy_size;
        // allocate memory for channel cache
        _image_data = MakeSharedAlignedDataPtr<float>(_size);
    }

    bool data_ok(false);

    StokesSlicer stokes_slicer = loader->GetImageSlicer(AxisRange(_z_index), _stokes_index);
    
    // TODO this will be less repetitive if we move more of this inside loader
    casacore::Array<float> data_as_array(stokes_slicer.slicer.length(), _image_data.get(), casacore::StorageInitPolicy::SHARE);
    data_ok = loader->GetSlice(data_as_array, stokes_slicer);
    loader->CloseImageIfUpdated();

    if (!data_ok) {
        // TODO how to cleanly include the session ID? Callback?
        // spdlog::error("Session {}: {}", _session_id, "Loading image cache failed.");
        spdlog::error("Loading image cache failed.");
        return false;
    }

    auto dt = t.Elapsed();
    auto& dims = loader->GetDims();
    spdlog::performance("Load {}x{} image Z {} pol. {} to cache in {:.3f} ms at {:.3f} MPix/s", dims.width, dims.height, _z_index, _stokes_index, dt.ms(), (float)(_size) / dt.us());

    _valid = true;
    return true;
}

void ChannelCache::SetChannel(int new_z_index, int new_stokes_index, int& frame_z_index, int& frame_stokes_index) {
    bool write_lock(true);
    queuing_rw_mutex_scoped cache_lock(&_mutex, write_lock);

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
        auto wrapper_ptr = std::make_shared<SharedChannelData>(this);
        // Now we can check atomically if the required channel is loaded 
        if (_valid && z_index == _z_index && stokes_index == _stokes_index) {
            // If yes, we return the wrapper
            return wrapper_ptr;
        }
        // Otherwise, if the channel changed between locks, the wrapper will be destroyed, and the lock will be released.
    }
    return nullptr;
}

} // namespace carta
