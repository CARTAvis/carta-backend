/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_TILECACHEGROUP_H_
#define CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_TILECACHEGROUP_H_

#include <mutex>

#include "Cache/ImageCache/CacheGroup/ChannelCacheGroup.h"
#include "Cache/ImageCache/TileCache.h"
#include "CacheGroup.h"

namespace carta {

class TileCacheGroup : public CacheGroup {
public:
    TileCacheGroup(std::shared_ptr<FileLoader> loader, std::shared_ptr<TilePool> pool);

    bool SetChannel(int z_index, int stokes_index) override;
    bool SetChannelMapChannel(int z_index, int stokes_index, bool needs_full_channel) override;
    void DisableChannelMap() override;
    void SetContoursEnabled(bool enable) override;
    void KeepChannel(int z_index, int stokes_index) override;

    bool HasChannel(int z_index, int stokes_index) override;
    SharedAlignedDataPtr<float> GetChannel(int z_index, int stokes_index) override;
    bool GetSlice(const StokesSlicer& stokes_slicer, float* data) override;
    TilePtr GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) override;

protected:
    // Contours need the full channel. So does a computed Stokes, because it has no mipmaps to make downsampled tiles from.
    bool NeedsFullChannel(int stokes_index);

    // TODO refine capacities of individual caches
    int _starting_capacity;

    // The current channel
    std::mutex _channel_mutex;
    int _z_index;
    int _stokes_index;

    bool _contours_enabled;

    // Full-resolution tiles of the current channel, and of earlier channels until they are evicted
    TileCache _main_cache;

    // Full-resolution tiles of other channels, for the channel map. It has no capacity when the channel map is disabled.
    TileCache _supplementary_cache;

    // Empty unless the full channel is needed, or an image histogram was calculated from it
    ChannelCacheGroup _full_channel_cache;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_TILECACHEGROUP_H_
