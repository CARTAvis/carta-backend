/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_CHANNELCACHE_H_
#define CARTA_SRC_CACHE_CHANNELCACHE_H_

#include "ImageData/FileLoader.h"
#include "Util/Memory.h"
#include "Util/Concurrency.h"

namespace carta {
    
struct SharedChannelData;

class ChannelCache : public std::enable_shared_from_this<ChannelCache> {
public:
    ChannelCache() : _size(0), _z_index(0), _stokes_index(0), _valid(false) {}
    ChannelCache(std::shared_ptr<FileLoader> loader) : _loader(loader), _size(0), _z_index(0), _stokes_index(0), _valid(false) {}
    ~ChannelCache();
    void SetChannel(int new_z_index, int new_stokes_index, int& frame_z_index, int& frame_stokes_index);
    bool Load();
    std::shared_ptr<SharedChannelData> ChannelData(int z_index, int stokes_index, bool load=true);
    bool GetSlice(const StokesSlicer& stokes_slicer, float* data);
protected:
    std::shared_ptr<FileLoader> GetLoader();
    std::weak_ptr<FileLoader> _loader;
    std::mutex _loader_mutex;

    size_t _size;
    SharedAlignedDataPtr<float> _image_data;
    queuing_rw_mutex _data_mutex;

    int _z_index;
    int _stokes_index;
    bool _valid;
    
    friend class SharedChannelData;
};

struct SharedChannelData {
public:
    SharedChannelData() {}
    SharedChannelData(std::shared_ptr<ChannelCache> cache) : _cache(cache), _lock(std::make_unique<queuing_rw_mutex_scoped>(&(_cache->_data_mutex), false)) {}
    ~SharedChannelData() = default;
    float* Get();
    size_t Size();
    void Unlock();
protected:
    std::shared_ptr<ChannelCache> _cache;
    std::unique_ptr<queuing_rw_mutex_scoped> _lock;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_CHANNELCACHE_H_
