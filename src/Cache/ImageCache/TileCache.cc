/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "TileCache.h"

#include <functional>

#include "Util/Image.h"

using namespace carta;

void TileCache::SetCapacity(int capacity) {
    std::unique_lock<std::mutex> guard(_tile_cache_mutex);
    if (capacity > 0) {
        if (auto pool = _pool.lock()) {
            pool->Grow(capacity - _capacity);
        }
        _capacity = capacity;
    }
}

void TileCache::Reset() {
    std::unique_lock<std::mutex> guard(_tile_cache_mutex);
    if (auto pool = _pool.lock()) {
        pool->Grow(-_capacity);
    }
    _capacity = 0;
    _map.clear();
    _queue.clear();
}

TileCache::~TileCache() {
    Reset();
}

TilePtr TileCache::GetTile(Key key) {
    // Will be loaded or retrieved from cache
    bool valid(false);

    std::unique_lock<std::mutex> guard(_tile_cache_mutex);

    if (_capacity == 0) {
        return nullptr;
    }

    if (_map.find(key) != _map.end()) {
        // Key is in cache
        Touch(key);
        valid = true;
    } else if (key.mip == 1) {
        // Not in cache; full-resolution tile
        // Load 2x2 chunk of tiles from image. The chunk does not have the tile if the tile is outside the image.
        valid = LoadChunk(key) && _map.find(key) != _map.end();
    }

    if (valid) {
        return UnsafePeek(key);
    }

    return nullptr;
}

TilePtr TileCache::UnsafePeek(Key key) {
    // Assumes that the tile is in the cache
    return _map.find(key)->second->second;
}

void TileCache::Touch(Key key) {
    // Move tile to the front of the queue
    // Assumes that the tile is in the cache
    auto tile = _map.find(key)->second->second;
    _queue.erase(_map.find(key)->second);
    _queue.push_front(std::make_pair(key, tile));
    _map[key] = _queue.begin();
}

void TileCache::Insert(Key key, TilePtr tile) {
    // If the tile is not in the map
    if (_map.find(key) == _map.end()) { // add if not found
        // Evict oldest tile if necessary
        if (_map.size() == _capacity) {
            _map.erase(_queue.back().first);
            _queue.pop_back();
        }

        // Insert the new tile
        _queue.push_front(std::make_pair(key, tile));
        _map[key] = _queue.begin();

    } else { // touch the tile
        Touch(key);
    }
}

bool TileCache::LoadChunk(Key key) {
    // Acquire pointers to loader and pool -- we're inside Get's mutex lock, so accessing the weak_ptr instances like this should be
    // thread-safe.
    auto loader = _loader.lock();
    if (!loader) {
        return false;
    }

    auto pool = _pool.lock();
    if (!pool) {
        return false;
    }

    // load a chunk from the file

    int chunk_x_min = (key.x_min / CHUNK_SIZE) * CHUNK_SIZE;
    int chunk_y_min = (key.y_min / CHUNK_SIZE) * CHUNK_SIZE;

    auto dims = loader->GetDims();
    int data_width = std::min(CHUNK_SIZE, (int)dims.width - chunk_x_min);
    int data_height = std::min(CHUNK_SIZE, (int)dims.height - chunk_y_min);

    if (key.x_min < 0 || key.y_min < 0 || data_width <= 0 || data_height <= 0) { // chunk is outside the image
        return false;
    }

    auto slicer = loader->GetImageSlicer(AxisRange(chunk_x_min, chunk_x_min + data_width - 1),
        AxisRange(chunk_y_min, chunk_y_min + data_height - 1), AxisRange(key.z_index), key.stokes_index);
    _chunk.resize(data_width * data_height);

    if (!loader->GetSlice(slicer, _chunk.data())) {
        return false;
    }

    // split the chunk into four tiles
    // TODO it should be possible to do this much more cleanly with a casacore slice -- but would it be faster?
    std::vector<TilePtr> tiles;
    std::vector<int> tile_widths;
    std::vector<int> tile_heights;

    for (int tile_row = 0; tile_row < 2; tile_row++) {
        for (int tile_col = 0; tile_col < 2; tile_col++) {
            tile_widths.push_back(std::max(0, std::min(TILE_SIZE, data_width - tile_col * TILE_SIZE)));
            tile_heights.push_back(std::max(0, std::min(TILE_SIZE, data_height - tile_row * TILE_SIZE)));
            tiles.push_back(pool->Pull());
            tiles.back()->resize(tile_widths.back() * tile_heights.back());
        }
    }

    std::function<void(TileIter, int, TileIter&)> do_nothing = [&](TileIter start, int width, TileIter& destination) {};

    std::function<void(TileIter, int, TileIter&)> do_copy = [&](TileIter start, int width, TileIter& destination) {
        std::copy(start, start + width, destination);
        std::advance(destination, width);
    };

    auto left_copy = do_copy;
    auto right_copy = (data_width > TILE_SIZE) ? do_copy : do_nothing;

    auto pos = _chunk.begin();
    auto row_read_end = pos;

    for (int tr : {0, 1}) {
        auto row_height = tile_heights[tr * 2];

        if (!row_height) {
            continue;
        }

        auto left = tiles[tr * 2]->begin();
        auto right = tiles[tr * 2 + 1]->begin();

        auto left_width = tile_widths[tr * 2];
        auto right_width = tile_widths[tr * 2 + 1];

        row_read_end += data_width * row_height;

        while (pos < row_read_end) {
            left_copy(pos, left_width, left);
            right_copy(pos + TILE_SIZE, right_width, right);
            std::advance(pos, data_width);
        }
    }

    // insert the 4 tiles into the cache
    std::vector<std::pair<int, int>> offsets = {{0, 0}, {TILE_SIZE, 0}, {0, TILE_SIZE}, {TILE_SIZE, TILE_SIZE}};
    auto tile_offset = offsets.begin();
    for (auto& t : tiles) {
        Key new_key(chunk_x_min + tile_offset->first, chunk_y_min + tile_offset->second, key.z_index, key.stokes_index, key.mip);

        if (new_key.x_min < chunk_x_min + data_width && new_key.y_min < chunk_y_min + data_height) {
            // this tile is within the bounds of the image
            Insert(new_key, t);
        }

        std::advance(tile_offset, 1);
    }

    return true;
}
