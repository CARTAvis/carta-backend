/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_THREADMANAGER_THREADMANAGER_H_
#define CARTA_SRC_THREADMANAGER_THREADMANAGER_H_

#include <omp.h>
#include <condition_variable>
#include <list>
#include <string>
#include <thread>

#define MAX_TILING_TASKS 8

namespace carta {

class Task {
public:
    virtual ~Task() = default;
    virtual void execute() = 0;
    virtual void OnError(const std::string& message) {}
};

class ThreadManager {
    static int _omp_thread_count;
    static std::list<Task*> _task_queue;
    static std::mutex _task_queue_mtx;
    static std::condition_variable _task_queue_cv;
    static std::list<std::thread*> _workers;
    static volatile bool _has_exited;

public:
    static void ApplyThreadLimit();
    static void SetThreadLimit(int count);
    static void StartEventHandlingThreads(int num_threads);
    static void QueueTask(Task*);
    static void ExitEventHandlingThreads();
};

} // namespace carta

#endif // CARTA_SRC_THREADMANAGER_THREADMANAGER_H_
