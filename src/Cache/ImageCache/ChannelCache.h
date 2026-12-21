/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_CHANNELCACHE_H_
#define CARTA_SRC_CACHE_IMAGECACHE_CHANNELCACHE_H_

#include <mutex>

#include "ImageData/FileLoader.h"
#include "Util/Memory.h"

namespace carta {

/** @brief A cache for the data of one channel.
 *  @details Data is loaded only by `Load`. The getters return nothing if the cache does not have the requested channel, and wait if the
 * cache is loading. The data that they return stays valid and unchanged when the cache loads another channel or is reset.
 */
class ChannelCache {
public:
    ChannelCache(std::shared_ptr<FileLoader> loader) : _loader(loader), _z_index(0), _stokes_index(0), _valid(false) {}

    bool Load(int z_index, int stokes_index);
    void Reset();

    bool HasChannel(int z_index, int stokes_index);
    SharedAlignedDataPtr<float> GetChannel(int z_index, int stokes_index);
    bool GetSlice(const StokesSlicer& stokes_slicer, float* data);

protected:
    // For use while the mutex is held
    bool UnlockedHasChannel(int z_index, int stokes_index) const;

    std::weak_ptr<FileLoader> _loader;

    std::mutex _mutex;
    SharedAlignedDataPtr<float> _image_data;
    int _z_index;
    int _stokes_index;
    bool _valid;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_CHANNELCACHE_H_
