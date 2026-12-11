/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_CACHEGROUP_H_
#define CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_CACHEGROUP_H_

#include "ImageData/FileLoader.h"

namespace carta {

struct LockWrapper;
using TilePtr = std::shared_ptr<std::vector<float>>;
using LockPtr = std::unique_ptr<LockWrapper>;

// TODO: in frame, enable / disable contour and channel map on demand, but enable computed stokes permanently if image contains computed
// stokes

class CacheGroup {
public:
    CacheGroup() {}
    virtual ~CacheGroup() = default;

    static std::shared_ptr<CacheGroup> GetCache(std::shared_ptr<FileLoader> loader);

    virtual void Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index);
    virtual void InvalidateChannelMap(int new_z_index);
    virtual bool Initialise();

    virtual LockPtr HasChannel(int z_index, int stokes_index);
    virtual LockPtr GetChannel(int z_index, int stokes_index, float*& data);
    virtual LockPtr GetSlice(const StokesSlicer& stokes_slicer, float*& data);
    virtual TilePtr GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min);
    
    virtual void PutTile(int z_index, int stokes_index, int mip, int x_min, int y_min, TilePtr tile);
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_CACHEGROUP_H_
