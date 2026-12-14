/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>

#include <gtest/gtest.h>
#include <omp.h>

#include "ImageData/Zarr/ZarrContext.h"
#include "Main/ProgramSettings.h"

using carta::ZarrContextOptions;

TEST(ZarrContextTest, FileIoThreadsArePassedOnWhenPositive) {
    EXPECT_EQ(ZarrContextOptions(3, -1, 1, 8).io_threads, 3U);
}

TEST(ZarrContextTest, FileIoThreadsOfZeroOrLessFollowTheCappedOpenMpThreads) {
    EXPECT_EQ(ZarrContextOptions(0, -1, 1, 8).io_threads, 4U);
    EXPECT_EQ(ZarrContextOptions(-4, -1, 1, 8).io_threads, 4U);
    EXPECT_EQ(ZarrContextOptions(0, -1, 1, 2).io_threads, 2U);
    EXPECT_EQ(ZarrContextOptions(0, -1, 1, 0).io_threads, 1U);
}

TEST(ZarrContextTest, DataCopyThreadsArePassedOnWhenPositive) {
    EXPECT_EQ(ZarrContextOptions(2, 7, 1, 8).decode_threads, 7U);
}

TEST(ZarrContextTest, DataCopyThreadsOfZeroOrLessFollowTheOpenMpThreads) {
    EXPECT_EQ(ZarrContextOptions(2, -1, 1, 8).decode_threads, 8U);
    EXPECT_EQ(ZarrContextOptions(2, 0, 1, 8).decode_threads, 8U);
    EXPECT_EQ(ZarrContextOptions(2, -1, 1, 0).decode_threads, 1U);
}

TEST(ZarrContextTest, ThreadCountsAreCapped) {
    const auto options = ZarrContextOptions(50000, 50000, 1, 8);
    EXPECT_EQ(options.io_threads, static_cast<unsigned int>(carta::ZARR_MAX_THREADS));
    EXPECT_EQ(options.decode_threads, static_cast<unsigned int>(carta::ZARR_MAX_THREADS));
    EXPECT_EQ(ZarrContextOptions(2, 0, 1, 1000).decode_threads, static_cast<unsigned int>(carta::ZARR_MAX_THREADS));
}

TEST(ZarrContextTest, CacheSizeIsGivenInGibibytes) {
    const auto options = ZarrContextOptions(2, -1, 8, 8);
    ASSERT_TRUE(options.cache_bytes.has_value());
    EXPECT_EQ(*options.cache_bytes, std::size_t{8} * 1024U * 1024U * 1024U);
}

TEST(ZarrContextTest, CacheSizeMayBeAFractionOfAGibibyte) {
    const auto options = ZarrContextOptions(2, -1, 2.5, 8);
    ASSERT_TRUE(options.cache_bytes.has_value());
    EXPECT_EQ(*options.cache_bytes, std::size_t{5} * 512U * 1024U * 1024U);
}

TEST(ZarrContextTest, CacheSizeOfZeroDisablesTheCache) {
    const auto options = ZarrContextOptions(2, -1, 0, 8);
    ASSERT_TRUE(options.cache_bytes.has_value());
    EXPECT_EQ(*options.cache_bytes, 0U);
}

TEST(ZarrContextTest, CacheSizeBelowZeroOrNotANumberHoldsNothing) {
    EXPECT_EQ(ZarrContextOptions(2, -1, -1, 8).cache_bytes, std::optional<std::size_t>(0));
    EXPECT_EQ(ZarrContextOptions(2, -1, std::nan(""), 8).cache_bytes, std::optional<std::size_t>(0));
}

TEST(ZarrContextTest, CacheSizeTooLargeForASizeIsCapped) {
    EXPECT_EQ(ZarrContextOptions(2, -1, 1e300, 8).cache_bytes, std::optional<std::size_t>(std::numeric_limits<std::size_t>::max()));
}

// The defaults are the settings' defaults: file IO capped at four threads, decoding on every OpenMP thread up to
// ZARR_MAX_THREADS, and a cache of 1 GiB
TEST(ZarrContextTest, TheDefaultsAreTheSettingsDefaults) {
    const auto options = carta::DefaultZarrContextOptions();
    const auto threads = static_cast<unsigned int>(omp_get_max_threads());
    EXPECT_EQ(options.io_threads, std::min(4U, threads));
    EXPECT_EQ(options.decode_threads, std::min(threads, static_cast<unsigned int>(carta::ZARR_MAX_THREADS)));
    EXPECT_EQ(options.cache_bytes, std::optional<std::size_t>(std::size_t{1} << 30));
}

// The context is shared by the whole test program. Each test that configures it puts the default context back,
// so that later tests read with the default cache and threads.
class ZarrContextConfigureTest : public ::testing::Test {
protected:
    void TearDown() override {
        carta::ConfigureZarrContext(ZARR_FILE_IO_CONCURRENCY, ZARR_DATA_COPY_CONCURRENCY, ZARR_CACHE_POOL_GIB, omp_get_max_threads());
    }
};

// ZarrCacheBytes is the cache size of the context in use. The loaders use it to choose a spectrum's cache pool.
TEST_F(ZarrContextConfigureTest, TheRecordedCacheIsTheConfiguredOne) {
    carta::ConfigureZarrContext(2, 1, 0.5, 1);
    EXPECT_EQ(carta::ZarrCacheBytes(), std::size_t{1} << 29);
    carta::ConfigureZarrContext(2, 1, 0, 1);
    EXPECT_EQ(carta::ZarrCacheBytes(), 0U);
}

TEST_F(ZarrContextConfigureTest, ConfigureThenGetDoesNotThrow) {
    EXPECT_NO_THROW(carta::ConfigureZarrContext(2, 1, 0, 1));
    EXPECT_NO_THROW(carta::GetZarrContext());
}

TEST_F(ZarrContextConfigureTest, TheContextIsSharedWhileItIsHeld) {
    carta::ConfigureZarrContext(2, 1, 0, 1);
    const auto first = carta::GetZarrContext();
    EXPECT_EQ(carta::GetZarrContext(), first);
}

TEST_F(ZarrContextConfigureTest, TheBackendDoesNotHoldTheContext) {
    carta::ConfigureZarrContext(2, 1, 0, 1);
    std::weak_ptr<const carta::zarr::Context> context = carta::GetZarrContext();
    EXPECT_TRUE(context.expired());
}
