/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "TileCacheGroup.h"
#include "Util/Key.h"

namespace carta {

TileCacheGroup::TileCacheGroup(std::shared_ptr<FileLoader> loader, std::shared_ptr<TilePool> pool)
    : _starting_capacity(0),
      _z_index(0),
      _stokes_index(0),
      _main_cache(std::make_shared<TileCache>(loader, pool)),
      _downsampled_cache(std::make_shared<TileCache>(loader, pool)),
      _downsampled_cache_enabled(false),
      _supplementary_cache(std::make_shared<TileCache>(loader, pool)),
      _supp_cache_enabled(false),
      _contours_cache(std::make_shared<ChannelCacheGroup>(loader)),
      _contours_cache_enabled(false) {
    auto dims = loader->GetDims();

    int tiles_x = (dims.width - 1) / TILE_SIZE + 1;
    int tiles_y = (dims.height - 1) / TILE_SIZE + 1;
    _starting_capacity = std::min(MAX_TILE_CACHE_CAPACITY, 2 * (tiles_x + tiles_y));

    // Main cache: used for full-resolution raster tiles and spatial profiles of current channel.
    _main_cache->SetCapacity(_starting_capacity);

    // Downsampled computed Stokes cache: enabled if at least Q and U are available.
    // Used *only* for current channel (channel map cache is used for other channels)
    // Populated when frame downsamples computed Stokes tiles
    int stokes_index;
    if (loader->GetStokesTypeIndex(CARTA::PolarizationType::Q, stokes_index) &&
        loader->GetStokesTypeIndex(CARTA::PolarizationType::U, stokes_index)) {
        _downsampled_cache_enabled = true;
        _downsampled_cache->SetCapacity(_starting_capacity);
    }

    // Channel map cache and contour (full channel) cache are enabled and disabled on demand.
}

bool TileCacheGroup::Initialise() {
    return true;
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
    supp_write_lock.release();

    // we need to update these whether the cache is enabled or not
    queuing_rw_mutex_scoped contours_write_lock(&_contours_cache_mutex, true);
    _contours_cache->Invalidate(new_z_index, new_stokes_index, returned_z_index, returned_stokes_index);
    contours_write_lock.release();

    _z_index = new_z_index;
    _stokes_index = new_stokes_index;
}

void TileCacheGroup::InvalidateChannelMap(int new_z_index) {
    queuing_rw_mutex_scoped supp_write_lock(&_supp_cache_mutex, true);
    if (!_supp_cache_enabled) {
        // enable the cache
        _supp_cache_enabled = true;
        _supplementary_cache->SetCapacity(_starting_capacity);
    }
    supp_write_lock.release();

    queuing_rw_mutex_scoped contours_write_lock(&_contours_cache_mutex, true);
    _contours_cache->InvalidateChannelMap(new_z_index);
}

void TileCacheGroup::SetContoursEnabled(bool enable) {
    queuing_rw_mutex_scoped contours_write_lock(&_contours_cache_mutex, true);
    if (enable && !_contours_cache_enabled) {
        _contours_cache_enabled = true;
        // This loads the main contour cache; the supplementary contour cache will be loaded on demand if it is enabled.
        _contours_cache->Initialise();
    } else if (!enable && _contours_cache_enabled) {
        _contours_cache_enabled = false;
    }
}

LockPtr TileCacheGroup::HasChannel(int z_index, int stokes_index) {
    queuing_rw_mutex_scoped contours_read_lock(&_contours_cache_mutex, false);
    if (_contours_cache_enabled) {
        return _contours_cache->HasChannel(z_index, stokes_index);
    }
    return nullptr;
}

LockPtr TileCacheGroup::GetChannel(int z_index, int stokes_index, float*& data) {
    queuing_rw_mutex_scoped contours_read_lock(&_contours_cache_mutex, false);
    if (_contours_cache_enabled) {
        return _contours_cache->GetChannel(z_index, stokes_index, data);
    }
    return nullptr;
}

LockPtr TileCacheGroup::GetSlice(const StokesSlicer& stokes_slicer, float*& data) {
    queuing_rw_mutex_scoped contours_read_lock(&_contours_cache_mutex, false);
    if (_contours_cache_enabled) {
        return _contours_cache->GetSlice(stokes_slicer, data);
    }
    return nullptr;
}

TilePtr TileCacheGroup::GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) {
    // Don't return full-resolution tiles here if the contour cache is enabled
    if (mip == 1) {
        queuing_rw_mutex_scoped contours_read_lock(&_contours_cache_mutex, false);
        if (_contours_cache_enabled) {
            return nullptr;
        }
        contours_read_lock.release();
    }

    auto key = TileKey(x_min, y_min, z_index, stokes_index, mip);

    queuing_rw_mutex_scoped channel_read_lock(&_channel_mutex, false);
    bool is_current_channel(z_index == _z_index && stokes_index == _stokes_index);

    if (is_current_channel) {
        if (mip == 1) {
            // full resolution -- main cache
            return _main_cache->GetTile(key);
        }

        if (Stokes::IsComputed(stokes_index)) {
            // downsampled -- computed Stokes only
            if (_downsampled_cache_enabled) {
                // this will not load any tiles that are not already in this cache
                return _downsampled_cache->GetTile(key);
            }
        }
    }

    // channel map cache
    queuing_rw_mutex_scoped supp_read_lock(&_supp_cache_mutex, false);
    if (_supp_cache_enabled) {
        return _supplementary_cache->GetTile(key);
    }
    supp_read_lock.release();

    return nullptr;
}

void TileCacheGroup::PutTile(int z_index, int stokes_index, int mip, int x_min, int y_min, TilePtr tile) {
    if (mip == 1 || !Stokes::IsComputed(stokes_index)) {
        return;
    }

    auto key = TileKey(x_min, y_min, z_index, stokes_index, mip);

    queuing_rw_mutex_scoped channel_read_lock(&_channel_mutex, false);
    bool is_current_channel(z_index == _z_index && stokes_index == _stokes_index);

    // Downsampled computed Stokes: main cache
    if (is_current_channel && _downsampled_cache_enabled) {
        _downsampled_cache->PutTile(key, tile);
        return;
    }

    // Downsampled computed Stokes: channel map cache
    queuing_rw_mutex_scoped supp_read_lock(&_supp_cache_mutex, false);
    if (_supp_cache_enabled) {
        _supplementary_cache->PutTile(key, tile);
    }
    supp_read_lock.release();
}

} // namespace carta
