/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_CHANNELCACHE_H_
#define CARTA_SRC_CACHE_IMAGECACHE_CHANNELCACHE_H_

#include "ImageData/FileLoader.h"
#include "Util/Concurrency.h"
#include "Util/Memory.h"

namespace carta {

struct LockWrapper {
    LockWrapper() {}
    LockWrapper(queuing_rw_mutex* mutex) : _lock(std::make_unique<queuing_rw_mutex_scoped>(mutex, false)) {}
    ~LockWrapper() = default;
    void Unlock();

protected:
    std::unique_ptr<queuing_rw_mutex_scoped> _lock;
    casacore::Array<float> _array;
    friend class ChannelCache;
};

using LockPtr = std::unique_ptr<LockWrapper>;

class ChannelCache {
public:
    ChannelCache() : _size(0), _z_index(0), _stokes_index(0), _valid(false) {}
    ChannelCache(std::shared_ptr<FileLoader> loader) : _loader(loader), _size(0), _z_index(0), _stokes_index(0), _valid(false) {}
    ~ChannelCache();
    void Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index);
    void InvalidateZ(int new_z_index);
    void InvalidateStokes(int new_stokes_index);
    void Reset();
    LockPtr HasChannel(int z_index, int stokes_index);
    LockPtr GetChannel(int z_index, int stokes_index, float*& data);
    LockPtr GetSlice(const StokesSlicer& stokes_slicer, float*& data);

protected:
    bool Load();

    std::shared_ptr<FileLoader> GetLoader();
    std::weak_ptr<FileLoader> _loader;
    std::mutex _loader_mutex;

    size_t _size;
    SharedAlignedDataPtr<float> _image_data;
    queuing_rw_mutex _data_mutex;

    casacore::Array<float> _image_cache_as_array;

    int _z_index;
    int _stokes_index;
    bool _valid;

    friend class ChannelCacheGroup;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_CHANNELCACHE_H_
