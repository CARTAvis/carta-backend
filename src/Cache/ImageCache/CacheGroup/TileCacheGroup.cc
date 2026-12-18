/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "TileCacheGroup.h"
#include "Util/Key.h"
#include "Util/Stokes.h"

namespace carta {

TileCacheGroup::TileCacheGroup(std::shared_ptr<FileLoader> loader, std::shared_ptr<TilePool> pool)
    : _z_index(0),
      _stokes_index(0),
      _contours_enabled(false),
      _main_cache(loader, pool),
      _supplementary_cache(loader, pool),
      _full_channel_cache(loader) {
    auto dims = loader->GetDims();

    int tiles_x = (dims.width - 1) / TILE_SIZE + 1;
    int tiles_y = (dims.height - 1) / TILE_SIZE + 1;
    _starting_capacity = std::min(MAX_TILE_CACHE_CAPACITY, 2 * (tiles_x + tiles_y));

    _main_cache.SetCapacity(_starting_capacity);
}

bool TileCacheGroup::NeedsFullChannel(int stokes_index) {
    return _contours_enabled || Stokes::IsComputed(stokes_index);
}

bool TileCacheGroup::SetChannel(int z_index, int stokes_index) {
    std::unique_lock<std::mutex> lock(_channel_mutex);
    _z_index = z_index;
    _stokes_index = stokes_index;
    lock.unlock();

    _supplementary_cache.Reset();

    if (NeedsFullChannel(stokes_index)) {
        return _full_channel_cache.SetChannel(z_index, stokes_index);
    }
    // Keep a channel that an image histogram read, until the channel changes. Drop the channel map's channel first,
    // so that HasChannel is about the main cache.
    _full_channel_cache.DisableChannelMap();
    if (!_full_channel_cache.HasChannel(z_index, stokes_index)) {
        _full_channel_cache.Reset();
    }
    return true;
}

bool TileCacheGroup::SetChannelMapChannel(int z_index, int stokes_index) {
    _supplementary_cache.SetCapacity(_starting_capacity);

    if (NeedsFullChannel(stokes_index)) {
        return _full_channel_cache.SetChannelMapChannel(z_index, stokes_index);
    }
    return true;
}

void TileCacheGroup::DisableChannelMap() {
    _supplementary_cache.Reset();
    _full_channel_cache.DisableChannelMap();
}

void TileCacheGroup::SetContoursEnabled(bool enable) {
    _contours_enabled = enable;
    if (!NeedsFullChannel(_stokes_index)) {
        _full_channel_cache.Reset();
    } else if (!_full_channel_cache.HasChannel(_z_index, _stokes_index)) {
        _full_channel_cache.SetChannel(_z_index, _stokes_index);
    }
}

void TileCacheGroup::KeepChannel(int z_index, int stokes_index) {
    if (z_index == _z_index && stokes_index == _stokes_index && !_full_channel_cache.HasChannel(z_index, stokes_index)) {
        _full_channel_cache.SetChannel(z_index, stokes_index);
    }
}

bool TileCacheGroup::HasChannel(int z_index, int stokes_index) {
    return _full_channel_cache.HasChannel(z_index, stokes_index);
}

SharedAlignedDataPtr<float> TileCacheGroup::GetChannel(int z_index, int stokes_index) {
    return _full_channel_cache.GetChannel(z_index, stokes_index);
}

bool TileCacheGroup::GetSlice(const StokesSlicer& stokes_slicer, float* data) {
    return _full_channel_cache.GetSlice(stokes_slicer, data);
}

TilePtr TileCacheGroup::GetTile(int z_index, int stokes_index, int mip, int x_min, int y_min) {
    // Do not load tiles of a channel that is already in memory
    if (mip != 1 || HasChannel(z_index, stokes_index)) {
        return nullptr;
    }

    std::unique_lock<std::mutex> lock(_channel_mutex);
    bool is_current_channel(z_index == _z_index && stokes_index == _stokes_index);
    lock.unlock();

    auto key = TileKey(x_min, y_min, z_index, stokes_index, mip);
    return is_current_channel ? _main_cache.GetTile(key) : _supplementary_cache.GetTile(key);
}

} // namespace carta
