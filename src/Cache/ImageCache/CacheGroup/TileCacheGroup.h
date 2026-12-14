/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_TILECACHEGROUP_H_
#define CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_TILECACHEGROUP_H_

#include "Cache/ImageCache/CacheGroup/ChannelCacheGroup.h"
#include "Cache/ImageCache/TileCache.h"
#include "CacheGroup.h"
#include "Util/Concurrency.h"

namespace carta {

class TileCacheGroup : public CacheGroup {
public:
    TileCacheGroup(std::shared_ptr<FileLoader> loader, std::shared_ptr<TilePool> pool);

    bool Initialise() override;
    void Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index) override;
    void InvalidateChannelMap(int new_z_index) override;
    void SetContoursEnabled(bool enable) override;

    LockPtr HasChannel(int z_index, int stokes_index) override;
    LockPtr GetChannel(int z_index, int stokes_index, float*& data) override;
    LockPtr GetSlice(const StokesSlicer& stokes_slicer, float*& data) override;
    TilePtr GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) override;

    void PutTile(int z_index, int stokes_index, int mip, int x_min, int y_min, TilePtr tile) override;

protected:
    // TODO refine capacities of individual caches
    int _starting_capacity;

    int _z_index;
    int _stokes_index;
    queuing_rw_mutex _channel_mutex;

    // Full-resolution tiles for a single channel
    std::shared_ptr<TileCache> _main_cache;

    // Downsampled tiles (computed Stokes only; enabled if image has computed Stokes)
    std::shared_ptr<TileCache> _downsampled_cache;
    bool _downsampled_cache_enabled;

    // Supplementary cache for channel map (enabled / disabled with channel map)
    // Contains full-resolution tiles and downsampled tiles (computed Stokes only)
    std::shared_ptr<TileCache> _supplementary_cache;
    bool _supp_cache_enabled;
    queuing_rw_mutex _supp_cache_mutex;

    // Channel cache(s) needed for contours (enabled / disabled with contours)
    std::shared_ptr<ChannelCacheGroup> _contours_cache;
    bool _contours_cache_enabled;
    queuing_rw_mutex _contours_cache_mutex;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_TILECACHEGROUP_H_
