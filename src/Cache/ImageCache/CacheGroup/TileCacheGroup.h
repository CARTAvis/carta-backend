/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_TILECACHEGROUP_H_
#define CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_TILECACHEGROUP_H_

#include "CacheGroup.h"

namespace carta {

class TileCache;
class ChannelCache;

class TileCacheGroup : public CacheGroup {
public:
    TileCacheGroup(std::shared_ptr<FileLoader> loader)
        : _z_index(0), _stokes_index(0), _loader(loader), _full_res_cache(loader), _downsampled_cache(loader), _downsampled_cache_enabled(false), _supplementary_cache(loader), _supp_cache_enabled(false), _contours_cache(loader), _contours_cache_enabled(false) {}
    ~TileCacheGroup();

    bool Initialise();
    void Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index) override;
    void InvalidateChannelMap(int new_z_index) override;
    LockPtr HasChannel(int z_index, int stokes_index) override;
    LockPtr GetChannel(int z_index, int stokes_index, float*& data) override;
    LockPtr GetSlice(const StokesSlicer& stokes_slicer, float*& data) override;
    TilePtr GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) override;

    void PutTile(int z_index, int stokes_index, int mip, int x_min, int y_min, TilePtr tile) override;

protected:
    int _z_index;
    int _stokes_index;
    std::mutex _channel_mutex;
    
    std::weak_ptr<FileLoader> _loader;
    std::mutex _loader_mutex;
    
    // Full-resolution tiles for a single channel
    std::shared_ptr<TileCache> _main_cache;

    // Downsampled computed Stokes tiles (enabled if image has computed Stokes)
    std::shared_ptr<TileCache> _downsampled_cache;
    bool _downsampled_cache_enabled;

    // Supplementary cache for channel map (enabled / disabled with channel map)
    std::shared_ptr<TileCache> _supplementary_cache;
    bool _supp_cache_enabled;
    queuing_rw_mutex _supp_cache_mutex;

    // Channel cache(s) needed for contours (enabled / disabled with contours)
    std::shared_ptr<CacheGroup> _contours_cache;
    queuing_rw_mutex _contours_cache_mutex;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_TILECACHEGROUP_H_
