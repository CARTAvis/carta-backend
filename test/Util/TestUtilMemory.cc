/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>
#include <unistd.h>
#include "Util/Memory.h"

class MemoryUtilTest : public ::testing::Test {};

TEST_F(MemoryUtilTest, TestUniqueAlignedDataPtr) {
    auto data = MakeUniqueAlignedDataPtr<float>(10);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(data.get()) % sysconf(_SC_PAGE_SIZE), 0);
}

TEST_F(MemoryUtilTest, TestSharedAlignedDataPtr) {
    auto data = MakeSharedAlignedDataPtr<float>(10);
    EXPECT_NE(data, nullptr);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(data.get()) % sysconf(_SC_PAGE_SIZE), 0);

    EXPECT_EQ(data.use_count(), 1);
    auto another_ptr = data;
    data[0] = 5;
    EXPECT_FLOAT_EQ(another_ptr[0], 5);
    EXPECT_EQ(data.use_count(), 2);

    data.reset();
    EXPECT_EQ(data, nullptr);
    EXPECT_EQ(another_ptr.use_count(), 1);
    EXPECT_FLOAT_EQ(another_ptr[0], 5);

    another_ptr[0] = 6;
    EXPECT_FLOAT_EQ(another_ptr[0], 6);
}
