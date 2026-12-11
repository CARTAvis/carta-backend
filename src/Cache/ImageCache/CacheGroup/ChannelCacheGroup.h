/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_CHANNELCACHEGROUP_H_
#define CARTA_SRC_CACHE_IMAGECACHE_CHANNELCACHEGROUP_H_

#include "CacheGroup.h"

namespace carta {

class ChannelCache;

class ChannelCacheGroup : public CacheGroup {
public:
    ChannelCacheGroup(std::shared_ptr<FileLoader> loader) : _main_cache(loader), _supplementary_cache(loader), _supp_cache_enabled(false), _supp_z_index(0), _supp_stokes_index(0) {}
    ~ChannelCacheGroup();

    bool Initialise();
    void Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index, bool channel_map = false) override;

    LockPtr HasChannel(int z_index, int stokes_index) override;
    LockPtr GetChannel(int z_index, int stokes_index, float*& data) override;
    LockPtr GetSlice(const StokesSlicer& stokes_slicer, float*& data) override;
    TilePtr GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) override;

protected:
    std::shared_ptr<ChannelCache> _main_cache;

    std::shared_ptr<ChannelCache> _supplementary_cache;
    bool _supp_cache_enabled;
    int _supp_z_index;
    int _supp_stokes_index;
    queuing_rw_mutex _supp_cache_mutex;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_CHANNELCACHEGROUP_H_
