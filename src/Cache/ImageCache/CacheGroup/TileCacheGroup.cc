/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "TileCacheGroup.h"
#include "Cache/ImageCache/ChannelCache.h"
#include "Cache/ImageCache/TileCache.h"
#include "Util/Key.h"

bool TileCacheGroup::Initialise() {
    // TODO set capacity
    // TODO determine if stokes cache should be on
}

void TileCacheGroup::Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index) {
    queuing_rw_mutex_scoped channel_write_lock(&_channel_mutex, true);
    
    // Nothing to be done for main or downsampled Stokes cache
    
    queuing_rw_mutex_scoped supp_write_lock(&_supp_cache_mutex, true);
    if (_supp_cache_enabled) {
        // disable the cache
        _supp_cache_enabled = false;
        // deallocate the cache memory
        _supplementary_cache->Reset();
    }
    _supp_cache_mutex.release();
    
    queuing_rw_mutex_scoped contours_write_lock(&_contours_cache_mutex, true);
    if (_contours_cache_enabled) {
        _contours_cache->Invalidate(new_z_index, new_stokes_index, returned_z_index, returned_stokes_index);
    }
    _contours_cache_mutex.release();
    
    _z_index = new_z_index;
    _stokes_index = new_stokes_index;
}

void TileCacheGroup::InvalidateChannelMap(int new_z_index) {
    queuing_rw_mutex_scoped supp_write_lock(&_supp_cache_mutex, true);
    if (_supp_cache_disabled) {
        // enable the cache
        _supp_cache_enabled = true;
    }
    _supp_cache_mutex.release();
    
    queuing_rw_mutex_scoped contours_write_lock(&_contours_cache_mutex, true);
    if (_contours_cache_enabled) {
        _contours_cache->InvalidateChannelMap(new_z_index);
    }
}

LockPtr TileCacheGroup::HasChannel(int z_index, int stokes_index) {
    queuing_rw_mutex_scoped contours_read_lock(&_contours_cache_mutex, false);
    if (_contours_cache_enabled && auto lock = _contours_cache->HasChannel(z_index, stokes_index)) {
        return lock;
    }
    return nullptr;
}

LockPtr TileCacheGroup::GetChannel(int z_index, int stokes_index, float*& data) {
    queuing_rw_mutex_scoped contours_read_lock(&_contours_cache_mutex, false);
    if (_contours_cache_enabled && auto lock = _contours_cache->GetChannel(z_index, stokes_index, data)) {
        return lock;
    }
    return nullptr;
}

LockPtr TileCacheGroup::GetSlice(const StokesSlicer& stokes_slicer, float*& data) {
    queuing_rw_mutex_scoped contours_read_lock(&_contours_cache_mutex, false);
    if (_contours_cache_enabled && auto lock = _contours_cache->GetSlice(stokes_slicer, data)) {
        return lock;
    }
    return nullptr;
}

TilePtr TileCacheGroup::GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) {
    auto key = TileKey(x_min, y_min, z_index, stokes_index, mip);
    
    queuing_rw_mutex_scoped channel_read_lock(&_channel_mutex, false);
    bool is_current_channel(z_index == _z_index && stokes_index == _stokes_index);
    channel_read_lock.release();
    
    if (mip == 1) {
        // full resolution -- main cache
        if (is_current_channel) {
            return _main_cache->GetTile(key);
        }

        // full resolution -- channel map cache
        queuing_rw_mutex_scoped supp_read_lock(&_supp_cache_mutex, false);
        if (_supp_cache_enabled) {
            return _supplementary_cache->GetTile(key);
        }
        supp_read_lock.release();
    } else if (Stokes::IsComputed(stokes_index)) {
        // downsampled -- computed Stokes only
        queuing_rw_mutex_scoped downsampled_read_lock(&_downsampled_cache_mutex, false);
        if (_downsampled_cache_enabled) {
            // this will not load any tiles that are not already in this cache
            return _downsampled_cache->GetTile(key);
        }
        downsampled_read_lock.release()
    }
    
    // We don't try the full channel cache here; if we need a downsampled tile that's not in the Stokes cache, the frame will try calling GetChannel.
    
    return nullptr;
}

void TileCacheGroup::PutTile(int z_index, int stokes_index, int mip, int x_min, int y_min, TilePtr tile) {
    if (!Stokes::IsComputed(stokes_index)) {
        return;
    }

    // Put a downsampled computed Stokes tile in the cache
    queuing_rw_mutex_scoped downsampled_read_lock(&_downsampled_cache_mutex, false);
    if (_downsampled_cache_enabled) {
        auto key = TileKey(x_min, y_min, z_index, stokes_index, mip);
        _downsampled_cache->PutTile(key, tile);
    }
}
