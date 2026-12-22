/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_CHANNELCACHEGROUP_H_
#define CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_CHANNELCACHEGROUP_H_

#include "CacheGroup.h"

namespace carta {

class ChannelCacheGroup : public CacheGroup {
public:
    ChannelCacheGroup(std::shared_ptr<FileLoader> loader) : _main_cache(loader), _supplementary_cache(loader) {}

    bool SetChannel(int z_index, int stokes_index) override;
    bool SetChannelMapChannel(int z_index, int stokes_index, bool needs_full_channel) override;
    void DisableChannelMap() override;

    /** @brief Release the memory of all caches. */
    void Reset();

    bool HasChannel(int z_index, int stokes_index) override;
    SharedAlignedDataPtr<float> GetChannel(int z_index, int stokes_index) override;
    bool GetSlice(const StokesSlicer& stokes_slicer, float* data) override;

protected:
    ChannelCache _main_cache;
    // For the channel map
    ChannelCache _supplementary_cache;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_CHANNELCACHEGROUP_H_
