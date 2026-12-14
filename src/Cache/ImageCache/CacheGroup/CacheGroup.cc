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

bool CacheGroup::Initialise() {
    // Must be implemented in subclasses
    return false;
}

void CacheGroup::Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index) {
    // Must be implemented in subclasses
}

void CacheGroup::InvalidateChannelMap(int new_z_index) {
    // Must be implemented in subclasses
}

void CacheGroup::SetContoursEnabled(bool enable) {
    // Must be implemented in subclasses
}

LockPtr CacheGroup::HasChannel(int z_index, int stokes_index) {
    // Must be implemented in subclasses
    return nullptr;
}

LockPtr CacheGroup::GetChannel(int z_index, int stokes_index, float*& data) {
    // Must be implemented in subclasses
    return nullptr;
}

LockPtr CacheGroup::GetSlice(const StokesSlicer& stokes_slicer, float*& data) {
    // Must be implemented in subclasses
    return nullptr;
}

TilePtr CacheGroup::GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) {
    // Must be implemented in subclasses
    return nullptr;
}

void CacheGroup::PutTile(int z_index, int stokes_index, int mip, int x_min, int y_min, TilePtr tile) {
    // Must be implemented in subclasses
}

} // namespace carta
