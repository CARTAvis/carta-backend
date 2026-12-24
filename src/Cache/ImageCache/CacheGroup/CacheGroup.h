/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_CACHEGROUP_H_
#define CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_CACHEGROUP_H_

#include "Cache/ImageCache/ChannelCache.h"
#include "ImageData/FileLoader.h"
#include "Util/TilePool.h"

namespace carta {

using TilePtr = std::shared_ptr<std::vector<float>>;

/** @brief The image caches of a frame.
 *  @details The functions which change the cached channels must not be called at the same time as each other. The getters can be called at
 * any time. They return nothing if the data is not cached, but GetTile reads a tile that is not cached from the file.
 */
class CacheGroup {
public:
    CacheGroup() {}
    virtual ~CacheGroup() = default;

    static std::shared_ptr<CacheGroup> GetCache(std::shared_ptr<FileLoader> loader, std::shared_ptr<TilePool> pool);

    /** @brief Change the current channel, load the data that it needs, and disable the channel map cache. */
    virtual bool SetChannel(int z_index, int stokes_index) = 0;

    /** @brief Enable the channel map cache for this channel.
     *  @details The full channel is loaded only if needs_full_channel is true, such as for downsampled tiles that no mipmap has.
     *  Otherwise the channel map cache keeps no channel, and tiles read only their own area.
     */
    virtual bool SetChannelMapChannel(int z_index, int stokes_index, bool needs_full_channel) = 0;
    virtual void DisableChannelMap() = 0;

    virtual void SetContoursEnabled(bool enable) {}

    /** @brief Keep the full data of the current channel until the channel changes. Does nothing for other channels. */
    virtual void KeepChannel(int z_index, int stokes_index) {}

    virtual bool HasChannel(int z_index, int stokes_index) = 0;
    virtual SharedAlignedDataPtr<float> GetChannel(int z_index, int stokes_index) = 0;
    virtual bool GetSlice(const StokesSlicer& stokes_slicer, float* data) = 0;
    virtual TilePtr GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) {
        return nullptr;
    }
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_CACHEGROUP_CACHEGROUP_H_
