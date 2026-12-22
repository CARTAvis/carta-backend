/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "Util/TilePool.h"
#include "Util/Image.h"
#include "Util/Nan.h"

using namespace carta;

TilePool::~TilePool() {
    // Wait until the pool is no longer in use
    std::unique_lock<std::mutex> guard(_tile_pool_mutex);
}

void TilePool::Grow(int size) {
    std::unique_lock<std::mutex> guard(_tile_pool_mutex);
    _capacity += size;
}

TilePtr TilePool::Pull() {
    std::unique_ptr<std::vector<float>> tile;
    std::unique_lock<std::mutex> guard(_tile_pool_mutex);
    if (!_stack.empty()) {
        tile = std::move(_stack.top());
        _stack.pop();
    }
    guard.unlock();

    if (!tile) {
        tile = std::make_unique<std::vector<float>>(TILE_SIZE * TILE_SIZE, FLOAT_NAN);
    }

    // Attach custom deleter to pool. If this throws, the deleter locks the mutex.
    return TilePtr(tile.release(), TilePtrDeleter(weak_from_this()));
}

// TODO: do we still need this attribute?
[[maybe_unused]] void TilePool::Push(std::unique_ptr<std::vector<float>>& unique_tile) noexcept {
    std::unique_lock<std::mutex> guard(_tile_pool_mutex);
    if ((int)_stack.size() < _capacity) {
        try {
            _stack.push(std::move(unique_tile));
        } catch (const std::bad_alloc&) {
            // The tile is deleted instead
        }
    }
}

void TilePool::TilePtrDeleter::operator()(std::vector<float>* raw_tile) const noexcept {
    std::unique_ptr<std::vector<float>> unique_tile(raw_tile);
    if (const auto pool = _pool.lock()) {
        pool->Push(unique_tile);
    }
}
