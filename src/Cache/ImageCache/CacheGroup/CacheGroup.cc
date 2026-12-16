/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "CacheGroup.h"
#include "ChannelCacheGroup.h"
#include "TileCacheGroup.h"

namespace carta {

std::shared_ptr<CacheGroup> CacheGroup::GetCache(std::shared_ptr<FileLoader> loader, std::shared_ptr<TilePool> pool) {
    if (loader->UseTileCache()) {
        return std::make_shared<TileCacheGroup>(loader, pool);
    }
    return std::make_shared<ChannelCacheGroup>(loader);
}

} // namespace carta
