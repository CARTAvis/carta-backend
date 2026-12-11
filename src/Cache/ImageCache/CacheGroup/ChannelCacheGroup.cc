/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "ChannelCacheGroup.h"
#include "Cache/ImageCache/ChannelCache.h"

namespace carta {
    

bool ChannelCacheGroup::Initialise() {
    return _main_cache->Load();
}

void ChannelCacheGroup::Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index) {
    _main_cache->Invalidate(new_z_index, new_stokes_index, returned_z_index, returned_stokes_index);
    queuing_rw_mutex_scoped write_lock(&_supp_cache_mutex, true);
    if (_supp_cache_enabled) {
        // disable the cache
        _supp_cache_enabled = false;
        // deallocate the cache memory
        _supplementary_cache->Reset();
        // update the Stokes in the supplementary cache
        _supplementary_cache->InvalidateStokes(new_stokes_index);
    }
}

void ChannelCacheGroup::InvalidateChannelMap(int new_z_index) {
    queuing_rw_mutex_scoped write_lock(&_supp_cache_mutex, true);
    if (_supp_cache_disabled) {
        // enable the cache
        _supp_cache_enabled = true;
    }
    _supplementary_cache->InvalidateZ(new_z_index);
    // No explicit Load(); it will be triggered on first request
}

LockPtr ChannelCacheGroup::HasChannel(int z_index, int stokes_index) {
    if (auto lock = _main_cache->HasChannel(z_index, stokes_index)) {
        return lock;
    }

    // Get read lock on supplementary cache
    queuing_rw_mutex_scoped read_lock(&_supp_cache_mutex, false);
    return _supplementary_cache->HasChannel(z_index, stokes_index);
}

LockPtr ChannelCacheGroup::GetChannel(int z_index, int stokes_index, float*& data) {
    if (auto lock = _main_cache->GetChannel(z_index, stokes_index, data)) {
        return lock;
    }

    // Get read lock on supplementary cache
    queuing_rw_mutex_scoped read_lock(&_supp_cache_mutex, false);
    return _supplementary_cache->GetChannel(z_index, stokes_index, data);
}

LockPtr ChannelCacheGroup::GetSlice(const StokesSlicer& stokes_slicer, float*& data) {
    if (auto lock = _main_cache->GetSlice(stokes_slicer, data)) {
        return lock;
    }

    // Get read lock on supplementary cache
    queuing_rw_mutex_scoped read_lock(&_supp_cache_mutex, false);
    return _supplementary_cache->GetSlice(stokes_slicer, data);
}

TilePtr TileCacheGroup::GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) {
    // TODO implement this for full-resolution tiles only, as a slice
    // TODO do the same in the loader
}

} // namespace carta
