/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_TILECACHEGROUP_H_
#define CARTA_SRC_CACHE_IMAGECACHE_TILECACHEGROUP_H_

#include "CacheGroup.h"

namespace carta {

class TileCache;

class TileCacheGroup : public CacheGroup {
public:
    TileCacheGroup(std::shared_ptr<FileLoader> loader) : _loader(loader), _full_res_cache(loader), _downsampled_cache(loader), _channel_cache(loader), _channel_cache_enabled(false) {}
    ~TileCacheGroup();

    bool Initialise();
    void Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index, bool channel_map = false) override;
    LockPtr HasChannel(int z_index, int stokes_index) override;
    LockPtr GetChannel(int z_index, int stokes_index, float*& data) override;
    LockPtr GetSlice(const StokesSlicer& stokes_slicer, float*& data) override;
    TilePtr GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) override;

protected:
    // Full-resolution tiles for a single channel
    std::shared_ptr<TileCache> _main_cache;

    // Downsampled computed Stokes tiles for a single channel (enabled if image has computed Stokes)
    std::shared_ptr<TileCache> _downsampled_cache;
    bool _downsampled_cache_enabled;

    // Supplementary cache for channel map; all mips (enabled / disabled with channel map)
    std::shared_ptr<TileCache> _supplementary_cache;
    bool _supplementary_cache_enabled;
    queuing_rw_mutex _supplementary_cache_mutex;

    // Channel cache needed for contours (enabled / disabled with contours)
    std::shared_ptr<ChannelCache> _channel_cache;
    bool _channel_cache_enabled;
    int _channel_z_index;
    int _channel_stokes_index;
    queuing_rw_mutex _channel_cache_mutex;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_TILECACHEGROUP_H_
