/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "ChannelCache.h"

namespace carta {
    
float* SharedChannelData::GetData() {
    return _image_data.get();
}
    
size_t SharedChannelData::Size() {
    return _size;
}
    
void SharedChannelData::Unlock() {
    _lock.release();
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
        return false;
    }

    auto dt = t.Elapsed();
    auto& dims = loader->GetDims();
    spdlog::performance("Load {}x{} image Z {} pol. {} to cache in {:.3f} ms at {:.3f} MPix/s", dims.width, dims.height, _z_index, _stokes_index, dt.ms(), (float)(_size) / dt.us());

    _valid = true;
    return true;
}

void ChannelCache::Invalidate(int new_z_index, int new_stokes_index) {
    bool write_lock(true);
    queuing_rw_mutex_scoped cache_lock(&_mutex, write_lock);
    _z_index = new_z_index;
    _stokes_index = new_stokes_index;
    _valid = false;
}

std::shared_ptr<SharedChannelData> ChannelCache::GetChannel() {
    if (_valid || Load()) {
        return std::make_shared<SharedChannelData>(_image_data, _mutex);
    }
    return nullptr;
}

} // namespace carta
