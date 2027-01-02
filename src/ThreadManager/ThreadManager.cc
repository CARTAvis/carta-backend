/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "ThreadManager.h"

#include <spdlog/spdlog.h>

namespace carta {
int ThreadManager::_omp_thread_count = 0;
std::list<Task*> ThreadManager::_task_queue;
std::mutex ThreadManager::_task_queue_mtx;
std::condition_variable ThreadManager::_task_queue_cv;
volatile bool ThreadManager::_has_exited = false;
std::list<std::thread*> ThreadManager::_workers;

void ThreadManager::ApplyThreadLimit() {
    // Skip application if we are already inside an OpenMP parallel block
    if (omp_get_num_threads() > 1) {
        return;
    }

    if (_omp_thread_count > 0) {
        omp_set_num_threads(_omp_thread_count);
    } else {
        omp_set_num_threads(omp_get_num_procs());
    }
}

void ThreadManager::SetThreadLimit(int count) {
    _omp_thread_count = count;
    ApplyThreadLimit();
}

void ThreadManager::QueueTask(Task* tsk) {
    std::unique_lock<std::mutex> lock(_task_queue_mtx);
    _task_queue.push_back(tsk);
    _task_queue_cv.notify_one();
}

void ThreadManager::StartEventHandlingThreads(int num_threads) {
    auto thread_lambda = []() {
        Task* tsk;

        do {
            std::unique_lock<std::mutex> lock(_task_queue_mtx);

            if (_task_queue.empty()) {
                _task_queue_cv.wait(lock);
            } else {
                tsk = _task_queue.front();
                _task_queue.pop_front();
                lock.unlock();
                try {
                    tsk->execute();
                } catch (const std::exception& err) {
                    spdlog::error("Error in worker thread: {}", err.what());
                    tsk->OnError(err.what());
                }
                delete tsk;
            }

            if (_has_exited) {
                return;
            }
        } while (true);
    };

    // Without worker threads, queued tasks would never run
    if (num_threads < 1) {
        spdlog::warn("Invalid event thread count {}. Using 2 instead.", num_threads);
        num_threads = 2;
    }

    // Start worker threads
    for (int i = 0; i < num_threads; i++) {
        _workers.push_back(new std::thread(thread_lambda));
    }
}

void ThreadManager::ExitEventHandlingThreads() {
    _has_exited = true;
    _task_queue_cv.notify_all();

    while (!_workers.empty()) {
        std::thread* thr = _workers.front();
        thr->join();
        _workers.pop_front();
        delete thr;
    }
}

} // namespace carta
