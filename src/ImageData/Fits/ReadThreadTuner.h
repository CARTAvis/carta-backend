/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_FITS_READTHREADTUNER_H_
#define CARTA_SRC_IMAGEDATA_FITS_READTHREADTUNER_H_

#include <algorithm>
#include <mutex>

namespace carta {

// Chooses how many threads read a file at once, from the bytes per ms that the steps of a read give. A file on an SSD
// that is not cached reads faster with many threads, and a cached file or a hard disk may read slower with them. A step
// tries twice or half the threads, and keeps them if they read more than 10% faster. Threads that read about as fast are
// not kept either way, as the times of a cold read vary that much. A try costs time, so after each try that fails, twice
// as many steps go by before the next, up to 32. The first step of a read is not measured, as it also pays for starting
// the read.
class ReadThreadTuner {
public:
    // Starts a read that reads `bytes` for each channel. A read of about as many bytes for each channel as the last, such
    // as the next box of a PV image, goes on from its threads and rate: such reads are often too short to tune on their
    // own. Another read starts again.
    void Begin(double bytes) {
        std::scoped_lock lock(_mutex);
        if (!((bytes > _bytes / 2) && (bytes < _bytes * 2))) {
            _threads = 0;
            _rate = 0;
            _probe = 0;
            _steps = 0;
            _interval = 1;
        }
        _bytes = bytes;
        _first = true;
    }

    // The threads for the next step, at most `max_threads`. A read that starts again starts with `initial`.
    int Threads(int initial, int max_threads) {
        std::scoped_lock lock(_mutex);
        _threads = std::clamp((_threads > 0) ? _threads : initial, 1, std::max(1, max_threads));
        if (_first) {
            return _threads;
        }
        if ((_rate > 0) && (_probe == 0) && (++_steps > _interval)) {
            _steps = 0;
            for (int tries = 0; (tries < 2) && (_probe == 0); ++tries) {
                const int probe = std::clamp(_up ? _threads * 2 : _threads / 2, 1, std::max(1, max_threads));
                _up = !_up;
                if (probe != _threads) {
                    _probe = probe;
                }
            }
        }
        return (_probe > 0) ? _probe : _threads;
    }

    // The bytes that a step with `threads` threads read in `ms` milliseconds
    void Report(int threads, double bytes, double ms) {
        std::scoped_lock lock(_mutex);
        if (_first) {
            _first = false;
            return;
        }
        const double rate = bytes / std::max(ms, 1e-3);
        if ((_probe > 0) && (threads == _probe)) {
            const bool more = (_probe > _threads);
            if (rate > _rate * 1.1) {
                // Keep the threads, and try the same way again at the next step
                _threads = _probe;
                _rate = rate;
                _up = more;
                _interval = 1;
                _steps = _interval;
            } else {
                _interval = std::min(2 * _interval, MAX_INTERVAL);
            }
            _probe = 0;
        } else if (threads == _threads) {
            _rate = (_rate > 0) ? (_rate + rate) / 2 : rate;
        }
    }

private:
    static constexpr int MAX_INTERVAL = 32;
    std::mutex _mutex;
    int _threads = 0;
    int _probe = 0;
    int _steps = 0;
    // The steps between tries
    int _interval = 1;
    bool _up = true;
    bool _first = true;
    double _rate = 0;
    double _bytes = 0;
};

} // namespace carta

#endif // CARTA_SRC_IMAGEDATA_FITS_READTHREADTUNER_H_
