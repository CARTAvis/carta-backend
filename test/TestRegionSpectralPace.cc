/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <cmath>
#include <thread>

#include <gtest/gtest.h>

#include "ImageData/RegionSpectralPace.h"

using namespace carta;

namespace {

casacore::Array<casacore::Bool> Mask(bool value) {
    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, 3, 2));
    mask = value;
    return mask;
}

RegionSpectralKey KeyAt(int x) {
    return RegionSpectralKey(casacore::IPosition(2, x, 5), casacore::IPosition(2, 3, 2), AxisRange(0, 9));
}

} // namespace

TEST(RegionSpectralPaceTest, SetChannelFillsEveryStatistic) {
    RegionSpectralPace pace;
    auto& state = pace.Begin(KeyAt(1), Mask(true), 0, 10);
    ASSERT_EQ(state.stats.size(), 11);
    for (const auto& [stat, values] : state.stats) {
        ASSERT_EQ(values.size(), 10);
        EXPECT_TRUE(std::isnan(values[3]));
    }

    // The pixels 1, 2 and -6: sum -3, sum of squares 41, mean -1, squared deviations 4 + 9 + 25
    state.SetChannel(3, {3, 2, -3, 41, -6, 2, 38}, 7.5);
    EXPECT_EQ(state.stats[CARTA::StatsType::NumPixels][3], 3);
    EXPECT_EQ(state.stats[CARTA::StatsType::NanCount][3], 2);
    EXPECT_EQ(state.stats[CARTA::StatsType::Sum][3], -3);
    EXPECT_EQ(state.stats[CARTA::StatsType::SumSq][3], 41);
    EXPECT_EQ(state.stats[CARTA::StatsType::Min][3], -6);
    EXPECT_EQ(state.stats[CARTA::StatsType::Max][3], 2);
    EXPECT_EQ(state.stats[CARTA::StatsType::Mean][3], -1);
    EXPECT_DOUBLE_EQ(state.stats[CARTA::StatsType::RMS][3], std::sqrt(41.0 / 3.0));
    EXPECT_DOUBLE_EQ(state.stats[CARTA::StatsType::Sigma][3], std::sqrt(19.0));
    EXPECT_EQ(state.stats[CARTA::StatsType::Extrema][3], -6);
    EXPECT_EQ(state.stats[CARTA::StatsType::FluxDensity][3], 7.5);
    EXPECT_TRUE(std::isnan(state.stats[CARTA::StatsType::Sum][4]));
}

TEST(RegionSpectralPaceTest, SetChannelWithNoOrOnePixel) {
    RegionSpectralPace pace;
    auto& state = pace.Begin(KeyAt(1), Mask(true), 0, 10);

    // No valid pixel: the counts are set, the rest stays NaN
    state.SetChannel(0, {0, 6, 0, 0, 0, 0, 0}, 1.0);
    EXPECT_EQ(state.stats[CARTA::StatsType::NumPixels][0], 0);
    EXPECT_EQ(state.stats[CARTA::StatsType::NanCount][0], 6);
    for (auto stat :
        {CARTA::StatsType::Sum, CARTA::StatsType::Mean, CARTA::StatsType::RMS, CARTA::StatsType::Sigma, CARTA::StatsType::SumSq,
            CARTA::StatsType::Min, CARTA::StatsType::Max, CARTA::StatsType::Extrema, CARTA::StatsType::FluxDensity}) {
        EXPECT_TRUE(std::isnan(state.stats[stat][0])) << stat;
    }

    // One pixel has no spread
    state.SetChannel(1, {1, 0, 4, 16, 4, 4, 0}, 1.0);
    EXPECT_EQ(state.stats[CARTA::StatsType::Sigma][1], 0);
    EXPECT_EQ(state.stats[CARTA::StatsType::Extrema][1], 4);
}

TEST(RegionSpectralPaceTest, NewKeyOrMaskStartsAgain) {
    RegionSpectralPace pace;
    auto mask = Mask(true);
    auto* state = &pace.Begin(KeyAt(1), mask, 0, 10);
    state->channels_done = 10;
    EXPECT_EQ(pace.End(*state, 10), 1.0);

    // The same key and mask continue
    state = &pace.Begin(KeyAt(1), Mask(true), 0, 10);
    EXPECT_EQ(state->channels_done, 10);

    // Another mask in the same bounding box
    state = &pace.Begin(KeyAt(1), Mask(false), 0, 10);
    EXPECT_EQ(state->channels_done, 0);
    EXPECT_EQ(pace.channels_done, 0);
    state->channels_done = 10;
    pace.End(*state, 10);

    // Another bounding box
    state = &pace.Begin(KeyAt(2), Mask(false), 0, 10);
    EXPECT_EQ(state->channels_done, 0);
}

TEST(RegionSpectralPaceTest, ProgressIsOfTheSlowestStokesThatTheThreadRead) {
    RegionSpectralPace pace;
    auto mask = Mask(true);
    auto key = KeyAt(1);

    // Stokes 1 reads 4 of 10 channels
    auto& first = pace.Begin(key, mask, 1, 10);
    EXPECT_EQ(pace.ReadLimit(first, 10), 10);
    first.channels_done = 4;
    EXPECT_FLOAT_EQ(pace.End(first, 10), 0.4);

    // Stokes 2 is behind, so it reads only up to stokes 1
    auto& second = pace.Begin(key, mask, 2, 10);
    EXPECT_EQ(pace.ReadLimit(second, 10), 4);
    second.channels_done = 2;
    // This thread has read stokes 1 since it last read stokes 2, so the progress is the smaller of the two
    EXPECT_FLOAT_EQ(pace.End(second, 10), 0.2);

    // Stokes 1 again: stokes 2 was read since, and it is behind
    auto& again = pace.Begin(key, mask, 1, 10);
    again.channels_done = 6;
    EXPECT_FLOAT_EQ(pace.End(again, 10), 0.2);

    // Another thread reads only stokes 1, so stokes 2 does not hold its progress back
    float other_progress(0);
    std::thread other([&]() {
        auto& state = pace.Begin(key, mask, 1, 10);
        other_progress = pace.End(state, 10);
    });
    other.join();
    EXPECT_FLOAT_EQ(other_progress, 0.6);
}

TEST(RegionSpectralPaceTest, AdvanceKeepsThePlaceOfAStoppedRead) {
    RegionSpectralPace pace;
    auto mask = Mask(true);
    auto key = KeyAt(1);
    auto& first = pace.Begin(key, mask, 1, 10);
    first.channels_done = 5;
    // The read stops without End
    pace.Advance(first);

    auto& second = pace.Begin(key, mask, 2, 10);
    EXPECT_EQ(pace.ReadLimit(second, 10), 5);
}

TEST(RegionSpectralPaceTest, EachRegionHasItsOwnPace) {
    RegionSpectralPaces paces;
    auto one = paces.Of(1);
    auto two = paces.Of(2);
    EXPECT_NE(one, two);
    EXPECT_EQ(one, paces.Of(1));
}

// A read that has the pace of a removed region keeps it. The region's next read starts a new pace.
TEST(RegionSpectralPaceTest, ARemovedPaceStaysWithItsRead) {
    RegionSpectralPaces paces;
    auto one = paces.Of(1);
    paces.Of(2);
    paces.Remove(1);
    EXPECT_EQ(paces.Count(), 1);
    EXPECT_EQ(one.use_count(), 1);
    EXPECT_NE(paces.Of(1), one);
    paces.Remove(ALL_REGIONS);
    EXPECT_EQ(paces.Count(), 0);
}
