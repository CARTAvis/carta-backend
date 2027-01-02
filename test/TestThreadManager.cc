/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include <future>
#include <stdexcept>

#include "ThreadManager/ThreadManager.h"

using namespace carta;

class ThrowingTask : public Task {
    std::promise<void>& _deleted;
    void execute() override {
        throw std::out_of_range("thrown by a test");
    }

public:
    ThrowingTask(std::promise<void>& deleted) : _deleted(deleted) {}
    ~ThrowingTask() override {
        _deleted.set_value();
    }
};

TEST(ThreadManagerTest, ExceptionInTaskDoesNotEndTheProgram) {
    std::promise<void> deleted;
    ThreadManager::QueueTask(new ThrowingTask(deleted));
    EXPECT_EQ(deleted.get_future().wait_for(std::chrono::seconds(10)), std::future_status::ready);
}
