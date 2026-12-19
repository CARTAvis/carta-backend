/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_UTIL_HDF5LOCK_H_
#define CARTA_SRC_UTIL_HDF5LOCK_H_

#include <mutex>

namespace carta {

/**
 * @brief Allows one thread at a time to use the HDF5 library.
 *
 * The HDF5 library keeps global state. Unless it is built with its thread-safe option, only one thread may use it at a time,
 * also for different files, while each image has its own mutex. Hold this lock around each use of the library, including the
 * destruction of casacore HDF5 objects, which flush or close the file. Hold it for one read at a time, not for a whole
 * calculation, so that reads of other images can run between. It is recursive, so that a function that holds it can call
 * another. Take it after an image mutex, and take no other CARTA mutex while it is held. Opening an image expression or a
 * concatenation holds it until all the images are open, because casacore opens them.
 */
class Hdf5Lock {
public:
    Hdf5Lock() : _lock(Mutex()) {}

private:
    static std::recursive_mutex& Mutex() {
        static std::recursive_mutex mutex;
        return mutex;
    }

    std::lock_guard<std::recursive_mutex> _lock;
};

} // namespace carta

#endif // CARTA_SRC_UTIL_HDF5LOCK_H_
