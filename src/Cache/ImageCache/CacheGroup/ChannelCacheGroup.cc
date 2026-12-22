/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "ChannelCacheGroup.h"

namespace carta {

bool ChannelCacheGroup::SetChannel(int z_index, int stokes_index) {
    DisableChannelMap();
    return _main_cache.Load(z_index, stokes_index);
}

bool ChannelCacheGroup::SetChannelMapChannel(int z_index, int stokes_index, bool needs_full_channel) {
    if (!needs_full_channel || _main_cache.HasChannel(z_index, stokes_index)) {
        // Keep at most the current channel and one channel map channel in memory
        _supplementary_cache.Reset();
        return true;
    }
    return _supplementary_cache.Load(z_index, stokes_index);
}

void ChannelCacheGroup::DisableChannelMap() {
    _supplementary_cache.Reset();
}

void ChannelCacheGroup::Reset() {
    _main_cache.Reset();
    _supplementary_cache.Reset();
}

bool ChannelCacheGroup::HasChannel(int z_index, int stokes_index) {
    return _main_cache.HasChannel(z_index, stokes_index) || _supplementary_cache.HasChannel(z_index, stokes_index);
}

SharedAlignedDataPtr<float> ChannelCacheGroup::GetChannel(int z_index, int stokes_index) {
    if (auto channel = _main_cache.GetChannel(z_index, stokes_index)) {
        return channel;
    }
    return _supplementary_cache.GetChannel(z_index, stokes_index);
}

bool ChannelCacheGroup::GetSlice(const StokesSlicer& stokes_slicer, float* data) {
    return _main_cache.GetSlice(stokes_slicer, data) || _supplementary_cache.GetSlice(stokes_slicer, data);
}

} // namespace carta
