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

    // Exit early *after* acquiring lock if the cache has already been loaded by another thread
    if (_valid) {
        return true;
    }

    if (_image_data == nullptr) {
        // allocate memory for channel cache
        _image_data = MakeSharedAlignedDataPtr<float>(_size);
    }

    // TODO replace this with internal call to loader
//     if (!_load_data(AxisRange(_z_index), _stokes_index, _image_data.get())) {
//         return false;
//     }
    
    // TODO don't forget timer and log 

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
