/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_CHANNELCACHE_H_
#define CARTA_SRC_CACHE_CHANNELCACHE_H_

#include "Util/Memory.h"

namespace carta {

struct SharedChannelData {
public:
    SharedChannelData(SharedAlignedDataPtr<float> image_data, queuing_rw_mutex& mutex, bool write_lock=false) : _image_data(image_data), _lock(std::make_unique<queuing_rw_mutex_scoped>(&mutex, write_lock));
    ~SharedChannelData() = default;
    float* Get();
    size_t Size();
    void Unlock();
protected:
    SharedAlignedDataPtr<float> _image_data;
    size_t _size;
    std::unique_ptr<queuing_rw_mutex_scoped> _lock;
};

class ChannelCache {
public:
    ChannelCache() : _loader(nullptr), _size(0), _z_index(0), _stokes_index(0), _valid(false);
    ChannelCache(std::shared_ptr<FileLoader> loader) : _loader(loader), _size(loader.GetDims().channel_size), _z_index(0), _stokes_index(0), _valid(false);
    ~ChannelCache() = default;
    void Invalidate(int new_z_index, int new_stokes_index);
    std::shared_ptr<SharedChannelData> GetChannel();
protected:
    bool Load();

    queuing_rw_mutex _mutex;

    size_t _size;
    SharedAlignedDataPtr<float> _image_data;
    
    // TODO; make this a weak ptr and refactor tile cache to match
    std::shared_ptr<FileLoader> _loader
    // TODO don't do that; put it on the loader
//     std::mutex& image_mutex

    int _z_index;
    int _stokes_index;
    bool _valid;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_CHANNELCACHE_H_
